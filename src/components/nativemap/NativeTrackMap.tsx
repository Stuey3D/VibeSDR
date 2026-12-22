/**
 * NativeTrackMap.tsx — ★★★ THE TRACK MAPS ON MAPLIBRE NATIVE (VibeSDR-v12-native-maps-plan.md). It replaces the WebView
 * page for every MapOverlay TRACK kind — 'airsea' (12-14, the first), and (12-15) 'aprs', 'dsc', 'ism' and the legacy
 * per-mode kinds 'ais', 'navtex', 'sondes', 'avdata', 'vormap'. The amateur / CW / HFDL maps stay on the WebView, and so
 * does any kind when the native map cannot start (onFail — the host then loads the WebView map for the session).
 * ★★★ ONE MAP, A TABLE PER KIND (src/mapkit/trackKinds.ts): the page's own per-kind track-layer options — the basemap
 *     profile, label / focus zooms, clusters and yielding pills, the sea areas by view, a selection holding the view,
 *     ISM's ROUTE / HEARD BY lines, the aviation map's aircraft keys. AIR & SEA is the table's `legacy` row: drawn exactly
 *     as it was on 12-14 (Stuart tested it all day) — every new behaviour is gated on !cfg.legacy.
 *
 * ★★★ THE SAME BRIDGE AS THE PAGE. MapOverlay and MapCardsHost talk to it exactly as they talk to the page: the same
 *     function names through `call(fn, …args)` (__trkPush is the items prop instead), and the same messages back through
 *     onMessage ({t:'cardsState'}, {t:'mapTap'}, {t:'trkSel'}, {t:'trkView'}, {t:'trkCard'}, {t:'trkTr'}, {t:'legend'},
 *     {t:'adsbPrefs'}, {t:'ndbSel'}, {t:'credits'}) — so the MAP CARDS (MapChrome) are the WebView map's, unchanged.
 * ★★ WHAT IS DRAWN, AND FROM WHERE: src/mapkit/airSeaFeatures.ts — the ADS-B layer's own maths and glyphs
 *    (web/mapkit/adsblayer.js), the items' own icon / label / card HTML (TrackItem), NDB's own marker (ndblayer.js).
 * ★★ THE TIER (src/mapkit/mapTier.ts) sets the rate the sources are rebuilt (2–5 Hz), the markers drawn ("N of M on the
 *    map" when it cuts), the trail length, the label count and the glide; a struggling first few seconds steps it down once.
 */
/* eslint-disable @typescript-eslint/no-explicit-any */
import React, { forwardRef, useCallback, useEffect, useImperativeHandle, useMemo, useRef, useState } from 'react';
import { PixelRatio, Platform, Pressable, ScrollView, StyleSheet, Text, View } from 'react-native';
import { Camera, Images, Map as MLMap, type CameraRef, type MapRef } from '@maplibre/maplibre-react-native';
import { Src, Lyr, geoJsonOf, useMapFps } from './mlSource';
import { probeRender } from '../../mapkit/mapProbe';
import { useMapAway } from './useMapAway';
import type { TrackItem } from '../../services/tracks';
import type { AdsbMapPrefs } from '../../services/adsbTypes';
import { nightRing, prepareNativeStyle } from '../../mapkit/nativeMapStyle';
import {
  adsb, EMPTY_FC, ingestAircraft, aircraftFeatures, acImageSvg, acTrail, acCardModel, acWhere, tones, itemFeatures, shapeFeatures,
  allTrailFeatures, arcFeatures, selTrailFeature, ringFeatures, rangeFeatures, parseRange, newLiveRange, liveCentreOf, rxFeature, rxSvg, budget, fitPoints,
  fitCamera, fcSig, placeAcLabels, placeItemLabels, ITEM_LABEL_PX, PLACE_LAYERS, isMajorCity, type CityName, acLabel, project, mppOf, ndbFeatures, airSeaLegend,
  type AcStore, type AcCardModel, type RangeData, type View as MapView, type NdbFeedBeacon,
} from '../../mapkit/airSeaFeatures';
import { frameVerdict, type TierParams } from '../../mapkit/mapTier';
import { trackKindCfg, type TrackKind } from '../../mapkit/trackKinds';
import { declutterTrack, clusterZoomsIn, clusterBadgeFeatures, clusterPillSvg, meshRouteFeatures, meshRouteTicks, meshRouteFitPts, type DeclutterOut } from '../../mapkit/trackFeatures';
import { trackLegendItems } from '../../mapkit/trackLegend';
import type { MeshRoute } from '../../utils/meshRoute';
import { acRaster, assetAsData, itemRaster, svgRaster } from './iconRaster';
import HtmlCard, { cardTitle, cardWords } from './HtmlCard';
import AcPopup from './AcPopup';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { SnapGlow, SnapPill } from './SnapMarks';
import { SnapTracker, SnapHome, snapCands, snapFrame, snapPillPlace, autoChoiceStored, autoChoiceStore, autoChoicePress, type AutoChoice, SNAP_STORE, HFDL_PAD_PT, SNAP_BOX_MS, type SnapCand } from '../../mapkit/mapSnap';

import { BASE_ICONS, STYLE_SRC, resolveUrls, type Urls } from './basemap';

export interface NativeTrackHandle { call: (fn: string, ...args: unknown[]) => void }
export type NativeAirSeaHandle = NativeTrackHandle;
export interface NativeCard { key: string; title: string; words: string; body: React.ReactNode }

export interface NativeTrackProps {
  /** ★★★ 12-15 which track map (trackKinds.ts) — default 'airsea'. The host keys the map on it: a new kind is a new map. */
  kind?: TrackKind;
  items: TrackItem[];
  rx: { lat: number; lon: number } | null;
  /** the basemap profile (trk.profile) — absent: the kind's own (trackKinds.ts) */
  profile?: string;
  /** the radio's /adsb/ (range outline, trails) — null = none (on-device sessions) */
  imageBase: string | null;
  adsbPrefs: AdsbMapPrefs;
  ndb: { beacons: NdbFeedBeacon[]; unheard: Array<{ lat: number; lon: number; ident: string }>; showUnheard: boolean } | null;
  tier: TierParams;
  /** the item's track for its card (trk.trail) */
  trail: (key: string) => Promise<[number, number][]>;
  onMessage: (m: Record<string, unknown>) => void;
  /** the selected item's card (MapChrome's item card slot), or null */
  onCard: (c: NativeCard | null) => void;
  /** "N of M on the map" ('' = all drawn) */
  onBudget: (words: string) => void;
  /** the map could not start (style / pack / GL) — the host falls back to the WebView map */
  onFail: (why: string) => void;
  /** the map is up — the host replays what it sent before (the WebView's onLoadEnd: the list's footprint, a row to focus) */
  onReady?: () => void;
  /** the first seconds' frames say this device struggles — the host steps the tier down once */
  onSlow: () => void;
  /** ★★★ 12-15 the safe area (SNAP's pill stays inside it) */
  insets?: { top: number; bottom: number; left: number; right: number };
}

const HYST = { slack: 0.3, inHyst: 0.6, inHold: 4000, centreFrac: 0.12, centreHold: 3000, minGap: 1500 };   // mapAutoFit.ts AUTOFIT_HYST
const GLIDE_MS = 2200;
const T = { ring: 'rgba(255,160,0,0.30)', ringLbl: 'rgba(255,184,51,0.6)', label: 'rgba(225,238,228,0.88)', halo: 'rgba(0,0,0,0.9)', range: 'rgb(255,56,210)' };
const FONT = ['JetBrains Mono Regular'], FONT_B = ['JetBrains Mono Bold'];

type Auto = 'on' | 'paused' | 'off';

const NativeTrackMap = forwardRef<NativeTrackHandle, NativeTrackProps>(function NativeTrackMap(p, ref) {
  probeRender('NativeTrackMap');   // ★ dev only (mapProbe)
  const cfg = useMemo(() => trackKindCfg(p.kind ?? 'airsea'), [p.kind]);
  const [urls, setUrls] = useState<Urls | null>(null);
  const [profile, setProfile] = useState(p.profile || cfg.profile);
  useEffect(() => { setProfile(p.profile || cfg.profile); }, [p.profile, cfg.profile]);
  const onFailRef = useRef(p.onFail); onFailRef.current = p.onFail;
  useEffect(() => { let live = true; resolveUrls().then((u) => { if (live) setUrls(u); }, (e) => onFailRef.current('pack: ' + String(e?.message ?? e))); return () => { live = false; }; }, []);
  const mapFps = useMapFps();   // ★★★ 12-21 ≤30, FRAME RATE obeyed (mlSource.ts)
  const style = useMemo(() => {
    if (!urls) return null;
    try { return prepareNativeStyle(STYLE_SRC, { basicUrl: urls.basic, reliefUrl: urls.relief, runwaysUrl: urls.runways, glyphs: urls.glyphs, profile }); }
    catch (e: any) { onFailRef.current('style: ' + String(e?.message ?? e)); return null; }
  }, [urls, profile]);
  const firstSymbol = useMemo(() => (style ? (style.layers as any[]).find((l) => l.type === 'symbol')?.id : undefined), [style]);

  const camRef = useRef<CameraRef>(null), mapRef = useRef<MapRef>(null);
  const pr = useRef(p); pr.current = p;
  const scale = Math.min(3, Math.max(1, PixelRatio.get()));

  // ── the view, the size, the selection, the camera's state ──
  const view = useRef<MapView | null>(null);
  const [viewTick, setViewTick] = useState(0);
  const size = useRef({ w: 0, h: 0 });
  const [sel, setSel] = useState<string | null>(null);
  const selRef = useRef<string | null>(null); selRef.current = sel;
  const auto = useRef<Auto>('on');
  const az = useRef<any>(null);
  const firstFit = useRef(true);
  const busyUntil = useRef(0);
  const userAt = useRef(0);
  const group = useRef('');
  const obst = useRef<{ w: number; h: number } | null>(null);
  const [note, setNote] = useState('');
  const [listFoot, setListFoot] = useState({ w: 0, h: 0 });   // ★★★ 12-15 the LIST's footprint (SNAP's pill keeps clear)
  const [budgetShown, setBudgetShown] = useState('');
  const fileText = useRef(new Map<string, string>());
  const trOk = useRef(new Map<string, { words: string; showing: boolean; busy: boolean; note: string }>());
  const [cardTick, setCardTick] = useState(0);
  const [selTrail, setSelTrail] = useState<[number, number][]>([]);
  const [acTr, setAcTr] = useState<Array<[number, number, number | null] | [number, number, number | null, number]> | null>(null);
  const [ndbSel, setNdbSel] = useState('');
  const [rangeData, setRangeData] = useState<RangeData | null>(null);
  const prefs = p.adsbPrefs;

  // ── the aircraft store, fed by each report (the items' _adsb) ──
  const store = useRef<AcStore>(new Map());
  // ★★ the live range outline (adsblayer liveRangeFix): grown from every new fix, redrawn at most every 1.5 s (rangeSoon)
  const liveRange = useRef(newLiveRange());
  const [liveV, setLiveV] = useState(0);
  const liveTimer = useRef<ReturnType<typeof setTimeout> | null>(null);
  useEffect(() => () => { if (liveTimer.current) clearTimeout(liveTimer.current); }, []);
  useEffect(() => {
    const grew = ingestAircraft(store.current, p.items, Date.now(), p.tier.trailPts, { lr: liveRange.current, centre: liveCentreOf(p.rx, rangeData) });
    if (grew && !liveTimer.current) liveTimer.current = setTimeout(() => { liveTimer.current = null; setLiveV((x) => x + 1); }, 1500);
  }, [p.items, p.tier.trailPts]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ 12-15 THE ITEMS UNDER THE AIRCRAFT KEEP THEIR ARRAY while they are the same objects (an aircraft report changes only
   *  the aircraft): the sea areas, trails, arcs and the build were all keyed on it and redone for every aircraft batch —
   *  the 900 sea areas' signature (every polygon stringified) twice a second (scripts/bench_native_maps_render.ts). */
  const restPrev = useRef<TrackItem[]>([]);
  const rest = useMemo(() => {
    const r = p.items.filter((i) => !i._adsb), o = restPrev.current;
    if (r.length === o.length && r.every((x, i) => x === o[i])) return o;
    restPrev.current = r; return r;
  }, [p.items]);
  /** ★★ 12-15 the receiver by value: the host hands a new { lat, lon } every render, and the range / rings / arcs were
   *  rebuilt (and the range outline re-sent) on each one */
  const rx = useMemo(() => p.rx, [p.rx?.lat, p.rx?.lon]);   // eslint-disable-line react-hooks/exhaustive-deps

  /* ── ★★★ 12-15 SNAP (mapSnap.ts — the UberSDR HFDL map's, here for HFDL and DSC positions): each NEW one flies the camera
   *  ★★★ AUTO IS SNAP where there is HFDL / DSC to follow (Stuart 12-15): AUTO on = follow, off = the camera stays put; the
   *  auto fit never moves the camera then (its first framing excepted); FIT frames everything once. None: AUTO = the auto fit.
   *  to it, its glow and pill follow, rings on arrival. Remembered on this device. The key only while there is something to
   *  follow (no dead key). A flight HOLDS the auto fit (cardsState 'paused') — FIT or AUTO hands the camera back. ── */
  /* ★★★ 12-21 TWO AUTO KEYS, ONE OWNER (Stuart, the Lenovo's PiAware + UberSDR HFDL map: "Auto – Fit to ADSB, Auto – Latest
   *  HFDL … only one at a time"): 'snap' = AUTO · latest HFDL flies to each new position (the auto fit held), 'fit' = AUTO ·
   *  fit to FIT TO's layer glides as the ADS-B map's, positions glow but are never flown to; 'off' = neither (mapSnap.ts). */
  const [choice, setChoice] = useState<AutoChoice>('snap');
  const choiceRef = useRef(choice); choiceRef.current = choice;
  const snapOn = choice === 'snap';
  const snapOnRef = useRef(snapOn); snapOnRef.current = snapOn;
  useEffect(() => { if (cfg.snap) AsyncStorage.getItem(SNAP_STORE).then((v) => setChoice(autoChoiceStored(v))).catch(() => {}); }, [cfg.snap]);
  /** what there is to follow (the follow key's words: AUTO · latest HFDL / DSC) */
  const [snapKinds, setSnapKinds] = useState({ hfdl: false, dsc: false });
  const snapKindsRef = useRef(snapKinds); snapKindsRef.current = snapKinds;
  const snapTr = useRef(new SnapTracker());
  const [snapLatest, setSnapLatest] = useState<SnapCand | null>(null);
  const [snapAny, setSnapAny] = useState(false);
  const snapAnyRef = useRef(snapAny); snapAnyRef.current = snapAny;
  const [snapRing, setSnapRing] = useState<{ seq: number; c: SnapCand } | null>(null);
  const snapFlyUntil = useRef(0);        // ★ a SNAP flight is under way: no builds, no breath
  const snapRingT = useRef<ReturnType<typeof setTimeout> | null>(null);
  /* ★★ 12-16 SNAP goes HOME a few seconds after it lands (Stuart: "time out after a few seconds and return to the full zoomed
   *  out level rather than waiting for another signal") — the view the first flight left (mapSnap.ts SnapHome) */
  const snapHome = useRef(new SnapHome<{ center: { lat: number; lon: number }; zoom: number }>());
  const snapHomeT = useRef<ReturnType<typeof setTimeout> | null>(null);
  const snapHomeOff = () => { snapHome.current.touch(); if (snapHomeT.current) { clearTimeout(snapHomeT.current); snapHomeT.current = null; } };
  useEffect(() => () => { if (snapRingT.current) clearTimeout(snapRingT.current); if (snapHomeT.current) clearTimeout(snapHomeT.current); }, []);
  const snapFlying = useCallback(() => Date.now() < snapFlyUntil.current, []);
  /** AUTO is SNAP on this map now (something to follow) */
  const snapMode = () => cfg.snap && snapAnyRef.current;
  /** ★★★ 12-21 nothing but SNAP moves the camera: there is something to follow and the fit is not the chosen owner */
  const snapOwns = () => snapMode() && choiceRef.current !== 'fit';
  useEffect(() => {
    if (!cfg.snap) return;
    const cs = snapCands(p.items), now = Date.now(), r = snapTr.current.update(cs, now);
    const hf = cs.some((c) => c.kind === 'hfdl'), ds = cs.some((c) => c.kind === 'dsc');
    setSnapKinds((was) => (was.hfdl === hf && was.dsc === ds ? was : { hfdl: hf, dsc: ds }));
    setSnapAny((was) => (was === r.any ? was : r.any));
    setSnapLatest((was) => (was === r.latest || (was && r.latest && was.key === r.latest.key && was.t === r.latest.t && was.lat === r.latest.lat && was.lon === r.latest.lon && was.via === r.latest.via && was.gs?.lat === r.latest.gs?.lat) ? was : r.latest));
    if (r.arrived) snapGo(r.arrived, r.fly && snapOnRef.current);
  }, [p.items]);   // eslint-disable-line react-hooks/exhaustive-deps
  const restRef = useRef(rest); restRef.current = rest;

  // ── the range outline: /adsb/range, on open and every 15 min while shown ──
  useEffect(() => {
    if (!p.imageBase || !prefs.range || !(p.kind == null || p.kind === 'airsea' || p.kind === 'avdata')) return;   // ★ 12-15 no range fetch where it is not drawn
    let live = true;
    const get = () => { fetch(p.imageBase + 'range', { cache: 'no-store' } as RequestInit).then((r) => (r.ok ? r.json() : null)).then((j) => { if (live) { const d = parseRange(j); if (d) setRangeData(d); } }).catch(() => {}); };
    get();
    const t = setInterval(get, 15 * 60_000);
    return () => { live = false; clearInterval(t); };
  }, [p.imageBase, prefs.range]);

  // ── the selection's trail: an aircraft's from the server (/adsb/trail/<hex>) or its own; an item's from the host ──
  useEffect(() => {
    setSelTrail([]); setAcTr(null);
    if (!sel) return;
    let live = true;
    const s = [...store.current.values()].find((x) => x.key === sel);
    if (s) {
      setAcTr(s.tr.slice());
      if (p.imageBase) fetch(p.imageBase + 'trail/' + encodeURIComponent(s.hex), { cache: 'no-store' } as RequestInit).then((r) => (r.ok ? r.json() : null)).then((j) => {
        if (!live || !j || !Array.isArray(j.pts)) return;
        const pts = (j.pts as any[]).filter((q) => Array.isArray(q) && Number.isFinite(Number(q[0])) && Number.isFinite(Number(q[1]))).slice(-pr.current.tier.trailPts * 4)
          .map((q) => (Number.isFinite(Number(q[3])) ? [Number(q[0]), Number(q[1]), q[2] == null ? null : Number(q[2]), Number(q[3])] : [Number(q[0]), Number(q[1]), q[2] == null ? null : Number(q[2])]) as [number, number, number | null] | [number, number, number | null, number]);   // ★★ 12-14 the time kept (the gaps)
        if (pts.length >= 2) setAcTr(pts);
      }).catch(() => {});
      return () => { live = false; };
    }
    // ★★★ 12-15 (not Air & Sea) tracklayer drawTrail: no dashed trail where the item's whole track is drawn already (_trk —
    //   the sondes), and the trail runs on to where the item is now
    if (!cfg.legacy && (restRef.current.find((i) => i.key === sel) as { _trk?: unknown } | undefined)?._trk) return () => { live = false; };
    p.trail(sel).then((pts) => {
      if (!live) return;
      const arr = (Array.isArray(pts) ? pts : []).filter((q) => Array.isArray(q) && Number.isFinite(q[0]) && Number.isFinite(q[1])).slice(-400);
      if (!cfg.legacy && arr.length) {
        const cur = restRef.current.find((i) => i.key === sel), l = arr[arr.length - 1];
        if (cur && Number.isFinite(cur.lat) && Number.isFinite(cur.lon) && (l[0] !== cur.lat || l[1] !== cur.lon)) arr.push([cur.lat, cur.lon]);
      }
      setSelTrail(arr);
    }, () => {});
    return () => { live = false; };
  }, [sel]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE FRAME: every 1/hz s — the aircraft (glided), the items, the budget, the labels ──
  const [frame, setFrame] = useState<{ ac: any; it: any; cl: any; nb: { b: any; u: any } | null } | null>(null);
  /** ★★★ 12-15 the track layer's last declutter (clusters, given-way pills, names) — not Air & Sea's */
  const decl = useRef<DeclutterOut | null>(null);
  const forceLabels = useRef(false);
  const acLabelled = useRef<Set<string>>(new Set());
  // ★ the basemap's major city names on screen (refreshed when the camera settles) — every label keeps off them
  const cities = useRef<CityName[]>([]);
  const cityBusy = useRef(false);
  const readCities = () => {
    const m = mapRef.current, st0 = style as any;
    if (!m || cityBusy.current || !st0) return;
    cityBusy.current = true;
    const ids = PLACE_LAYERS.filter((id) => (st0.layers as any[]).some((l) => l.id === id));
    void Promise.all(ids.map((id) => m.queryRenderedFeatures({ layers: [id] }).then((fs) => {
      const lay = (st0.layers as any[]).find((l) => l.id === id), sz = typeof lay?.layout?.['text-size'] === 'number' ? lay.layout['text-size'] : 16;
      return fs.filter((f) => isMajorCity(f.properties as any) && f.geometry?.type === 'Point')
        .map((f) => ({ lon: (f.geometry as GeoJSON.Point).coordinates[0], lat: (f.geometry as GeoJSON.Point).coordinates[1], name: String((f.properties as any)?.name ?? ''), size: sz }));
    }, () => [] as CityName[]))).then((all) => { cities.current = all.flat(); }).finally(() => { cityBusy.current = false; });
  };
  const itemLabelled = useRef<Map<string, 'r' | 'l'>>(new Map());
  const lastLabelAt = useRef(0);
  const images = useRef<Record<string, { source: unknown; sdf?: boolean }>>({});
  const [imagesV, setImagesV] = useState(0);
  const budgetWords = useRef('');
  const addImage = (id: string, mk: () => { uri: string; scale: number } | null): boolean => {
    if (images.current[id]) return false;
    const r = mk();
    if (!r) return false;
    images.current = { ...images.current, [id]: { source: { uri: r.uri, scale: r.scale } } };
    return true;
  };
  const sent = useRef<{ acS: string; itS: string; clS: string; ac: any; it: any; cl: any; nb: { b: any; u: any } | null } | null>(null);
  const nbMemo = useRef<{ src: unknown; un: unknown; show: unknown; nb: { b: any; u: any } } | null>(null);
  const lastBuildAt = useRef(0);
  const movingAt = useRef(0);
  const build = useCallback(() => {
    const q = pr.current, now = Date.now(), v = view.current, z = v?.zoom ?? 3;
    lastBuildAt.current = now;
    const acAll = [...store.current.values()];
    const b = budget(acAll, restRef.current, q.tier.maxMarkers, { selected: selRef.current, rx: q.rx });
    if (b.words !== budgetWords.current) { budgetWords.current = b.words; q.onBudget(b.words); setBudgetShown(b.words); }
    const vb: [number, number, number, number] | null = v ? padBox(v) : null;
    /* ★★★ 12-14 ZOOMED IN, ONLY WHAT IS NEAR THE VIEW (Stuart's Mac, a pan: the JS thread 53 % busy, mostly turning numbers
     *  into text — every aircraft's place, glided and sent 5 times a second, with 20 of 435 on the screen). From zoom 6 the
     *  aircraft and the point items are kept to the padded view (a screen beyond each edge — a pan has its neighbours
     *  ready); the picked one always. Zoomed out the view holds them all anyway (and that runs once a second). */
    if (vb && z >= 6) {
      const inV = (la: number, lo: number) => la >= vb[0] && la <= vb[2] && lo >= vb[1] && lo <= vb[3];
      const selK = selRef.current;
      b.ac = b.ac.filter((s) => s.key === selK || inV(s.fix.lat, s.fix.lon));
      b.items = b.items.filter((i) => { const ll = i as { lat?: number; lon?: number }; return i.key === selK || !Number.isFinite(ll.lat) || !Number.isFinite(ll.lon) || inV(ll.lat as number, ll.lon as number); });
    }
    const it = itemFeatures(b.items, { selected: selRef.current, zoom: z, view: vb });
    // ★ labels: decided at most twice a second (adsblayer LABEL_EVERY_MS), sticky, capped by the tier — the aircraft by the
    //   layer's rule, the items' names by the tracklayer's (its own pass, from Leaflet zoom 3), each as the WebView does
    // ★★★ 12-15 (not Air & Sea) a settled move places the names and the clusters again at once — the clock may not build
    //   again for seconds zoomed out, and a cluster must split as soon as the zoom has changed
    if (v && (now - lastLabelAt.current >= 500 || ((!cfg.legacy || cfg.clusters) && forceLabels.current))) {
      lastLabelAt.current = now; forceLabels.current = false;
      const M = adsb().maths;
      const acs = prefs.labels || isAc(selRef.current)
        ? b.ac.filter((s) => prefs.labels || s.key === selRef.current).map((s) => {
          const w = acWhere(s, now, q.tier.animate), l = acLabel(s.a);
          return { key: s.key, lat: w.lat, lon: w.lon, lines: [l.name, l.alt], sel: s.key === selRef.current, em: !!M.emergencyOf(s.a) };
        }) : [];
      acLabelled.current = placeAcLabels(v, acs, q.rx, acLabelled.current, q.tier.labels, cities.current);
      if (cfg.legacy && !cfg.clusters) {   // ★★★ 12-17 Air & Sea clusters now (trackKinds clusters) — the declutter below
        itemLabelled.current = z >= cfg.labelZoomGL ? placeItemLabels(v, it.drawn, selRef.current, q.rx, cities.current) : new Map(
          selRef.current ? [[selRef.current, 'r' as const]] : []);
      } else {
        /* ★★★ 12-15 THE TRACK LAYER's OWN DECLUTTER (tracklayer declutter): the clusters (ISM's nodes at 18 pt, the NAVTEX
         *  warnings, the met pills at every zoom, an icon hidden below its _mz no obstacle and nameless, the names, then the
         *  yielding pills last — trackFeatures.ts declutterTrack */
        const selK = selRef.current, byKey = new Map(b.items.map((i) => [i.key, i as TrackItem & { _cl?: unknown; _y?: unknown; _mz?: number }]));
        const din = it.drawn.map((d) => {
          const src = byKey.get(d.key), g = src ? cfg.clusterOf(src) : '';
          return { ...d, group: g, yields: !!src?._y || (!!g && cfg.yieldGroups.includes(g)), zhid: src?._mz != null && z < src._mz - 1 && d.key !== selK };
        });
        const labelsOn = z >= cfg.labelZoomGL;
        const dc = declutterTrack(v, din, { selected: selK, rx: q.rx, cities: cities.current, labelsOn,
                                            clusters: cfg.clusters ? { zoomGL: cfg.clusterZoomGL, px: cfg.clusterPx, always: cfg.clusterAlways } : null });
        if (!labelsOn && selK) dc.labels.set(selK, 'r');   // ★ the selected one's name, as below the label zoom on Air & Sea
        decl.current = dc;
        itemLabelled.current = dc.labels;
      }
    }
    const ac = aircraftFeatures(b.ac, now, { selected: selRef.current, animate: q.tier.animate, labelled: acLabelled.current });
    const drawnBy = new Map(it.drawn.map((d) => [d.key, d]));
    for (const f of it.fc.features) {
      const pp = f.properties as any, side = itemLabelled.current.get(pp.k);
      pp.L = side ? 1 : 0;
      // ★ .vtl-lb: 3 px clear of the icon's box, right of it or (when that side is taken) left
      const d = drawnBy.get(pp.k), gap = ((d?.hasIcon ? d.w / 2 : 0) + 3) / ITEM_LABEL_PX;
      pp.lo = side === 'l' ? [-gap, 0] : [gap, 0];
      pp.la = side === 'l' ? 'right' : 'left';
    }
    // ★ pictures, made once each
    let added = false;
    const T0 = tones();
    for (const id of ac.images) {
      const m = id.match(/^ac-(.+)-([a-z]+?)(-g)?$/);
      if (m) added = addImage(id, () => acRaster(id, acImageSvg(m[1], m[2]), T0[m[2]] ?? T0.fresh, !!m[3], scale)) || added;
    }
    for (const [id, sp] of it.specs) {
      added = addImage(id, () => itemRaster(sp, scale, false)) || added;
      if (selRef.current) added = addImage(id + '-s', () => itemRaster(sp, scale, true)) || added;
    }
    for (const f of it.fc.features) { const pp = f.properties as any; if (pp.sel && pp.img) pp.img = pp.img + '-s'; }
    // ★★★ 12-15 the gathered and the given-way are not drawn; the standing marker carries the count (.vtl-cl)
    let cl: any = EMPTY_FC;
    if ((!cfg.legacy || cfg.clusters) && decl.current) {
      const dc = decl.current, selK = selRef.current;
      if (dc.hidden.size) it.fc.features = it.fc.features.filter((f) => { const k = (f.properties as any).k; return k === selK || !dc.hidden.has(k); });
      if (dc.heads.size) {
        const cb = clusterBadgeFeatures(dc.heads, drawnBy);
        for (const w of cb.widths) added = addImage('cl-pill-' + w, () => svgRaster('cl-pill-' + w, clusterPillSvg(w), w + 3, 18, scale)) || added;
        cl = cb.fc;
      }
    }
    let nb: { b: any; u: any } | null = null;
    if (q.ndb) {
      // ★★ 12-14 the beacons only change with their feed: made again only then (the same objects otherwise — nothing sent)
      const nk = nbMemo.current;
      if (nk && nk.src === q.ndb.beacons && nk.un === q.ndb.unheard && nk.show === q.ndb.showUnheard) nb = nk.nb;
      else {
        const n = ndbFeatures(q.ndb.beacons, q.ndb.unheard, q.ndb.showUnheard);
        for (const [id, svg] of n.images) added = addImage(id, () => svgRaster(id, svg, 34, 18, scale)) || added;
        nb = { b: n.b, u: n.u };
        nbMemo.current = { src: q.ndb.beacons, un: q.ndb.unheard, show: q.ndb.showUnheard, nb };
      }
    }
    if (added) setImagesV((x) => x + 1);
    /* ★★★ 12-14 SEND ONLY WHAT CHANGED (Stuart's Mac: the map took the power from 1 to 3 W, P-cores to 4 GHz; the JS thread
     *  was busy all the time stringifying). Each layer was handed to MapLibre whole 5 times a second — serialised, crossed
     *  to native, every tile cut again on the GPU — even zoomed out, where an aircraft moves well under a pixel a second.
     *  Now a layer whose drawing is the same (places to half a pixel at this zoom, every drawn property) keeps its old
     *  object, which React does not send again; nothing changed at all = no render. */
    const qd = 180 / (512 * Math.pow(2, z));
    const acS = fcSig(ac.fc, qd), itS = fcSig(it.fc, qd), clS = cl.features.length ? fcSig(cl, qd) : '', last = sent.current;
    const acOut = last && last.acS === acS ? last.ac : ac.fc, itOut = last && last.itS === itS ? last.it : it.fc, clOut = last && last.clS === clS ? last.cl : cl;
    if (!last || acOut !== last.ac || itOut !== last.it || nb !== last.nb || clOut !== last.cl) {
      sent.current = { acS, itS, clS, ac: acOut, it: itOut, cl: clOut, nb };
      setFrame({ ac: acOut, it: itOut, cl: clOut, nb });
    }
    // ★ the selected aircraft's card follows its live values
    if (isAc(selRef.current)) { setCardTick((x) => x + 1); placePop(); }
  }, [prefs.labels, scale]);   // eslint-disable-line react-hooks/exhaustive-deps
  //   ★★★ 12-15 the items through restRef, never a dependency: keyed on them, `build` was a new function for every report, so
  //   the effect below built at once for every batch (mid camera move and mid SNAP flight too) and the clock was restarted
  //   each time — the rule just below did nothing. Now a report only marks the map stale, as it says.
  /* ★★★ 12-14 NEW DATA WAITS FOR THE MAP'S OWN CLOCK — EVERYTHING MOVES TOGETHER (Stuart's Mac, 658, ~400 aircraft: the JS
   *  thread ~50 % busy with the map open, ~16 % shut; Stuart: "can you not schedule the updates so they all move
   *  together"). The once-a-second rule held the TIMER, but every batch from the server (several a second) changed
   *  p.items and built at once — so the rule did nothing and the aircraft stepped at random moments. Now new data only
   *  marks the map stale; the clock below draws it with everything else (≤1 s zoomed out, the tier's rate zoomed in). A
   *  pick, the first data and the beacons' feed still draw at once. */
  const itemsAt = useRef(0);   // ★ when the data last changed (the clock's "something new to draw")
  useEffect(() => { itemsAt.current = Date.now(); if (lastBuildAt.current === 0) build(); }, [build, p.items]);   // the first data at once; then the clock
  useEffect(() => { build(); }, [build, sel, p.ndb]);
  const away = useMapAway((a) => { if (!a) build(); });
  useEffect(() => {
    /* ★★★ 12-14 THE RATE FOLLOWS THE ZOOM (Stuart's Mac, after the send-only-changes pass: "still peaking up but not as
     *  much … a bit more bursty"). Zoomed out (below 6) an aircraft takes minutes to cross a pixel, yet with 400 of them
     *  one crosses on nearly every frame — so the whole layer still went over 5 times a second, for motion nobody can see.
     *  There: once a second. Zoomed in, where the glide shows, the tier's rate. New data, a pick and a camera move still
     *  draw at once (the effects above call build directly). */
    /* ★★★ 12-14 ONCE A SECOND UNLESS THE GLIDE CAN BE SEEN (Stuart: "on hfdl the updates are only once a second anyway …
     *  new aircraft taking an extra second to appear is not an issue" — and "adsb is where it will show"). The glide is
     *  JS here (deadReckon per aircraft per frame), not the GPU. Below zoom 8 an airliner moves under a few points a
     *  second: a second's step. From 8 in (ADS-B near the receiver — at 11 a second's step would be ~10 points) the
     *  tier's rate, and cheap there: only the aircraft near the view are built (the culling in build). A tick that finds
     *  a build within the second (new data, a pick, a settled move — they build at once) skips. */
    const t = setInterval(() => {
      /* ★★★ 12-14 NOTHING IS REBUILT WHILE THE CAMERA MOVES — as the web's map (Stuart: on the web "the more I violently
       *  pan the less power it's using", ~4 W; the app reached 9 W). The aircraft are map features: the GPU carries them
       *  with the pan and the zoom; the move's end builds at once (onRegion done). 400 ms of quiet = still moving. */
      if (movingAt.current && Date.now() - movingAt.current < 400) return;
      if (away.current) return;   // ★★ 12-15 the app in the background: nothing drawn, nothing built (one build on the way back)
      if (Date.now() < snapFlyUntil.current) return;   // ★★★ 12-15 a SNAP flight: nothing is rebuilt until it lands
      if ((view.current?.zoom ?? 3) < 8 && Date.now() - lastBuildAt.current < 950) return;
      /* ★★ 12-14 NOTHING NEW AND NOTHING THAT COULD BE SEEN TO MOVE = NO BUILD (Stuart, world view: VibeSDR "bouncing between
       *  22-70%"). Zoomed out, a 600 kt airliner crosses one point in many seconds — the once-a-second build redrew the same
       *  picture. With no new data since the last build, wait the time 600 kt takes to cross a point here (1–10 s); new
       *  data still draws within the second. */
      const v = view.current;
      if (v && v.zoom < 8 && itemsAt.current <= lastBuildAt.current) {
        const mPerPt = 40075016.686 * Math.cos((v.lat || 0) * Math.PI / 180) / (512 * Math.pow(2, v.zoom));
        if (Date.now() - lastBuildAt.current < Math.min(10000, Math.max(950, (mPerPt / 309) * 1000))) return;
      }
      build();
    }, Math.round(1000 / Math.max(1, p.tier.hz)));
    return () => clearInterval(t);
  }, [build, p.tier.hz]);
  useEffect(() => {
    let live = true;
    void Promise.all(Object.entries(BASE_ICONS).map(async ([id, e]) => {
      const d = await assetAsData((e.source as { uri: string }).uri);
      if (live) images.current = { ...images.current, [id]: d ? { source: { uri: d, scale: 2 }, sdf: true } : e };   // ★ the image is set once: the data: one, else the file
    })).then(() => { if (live) setImagesV((x) => x + 1); });
    return () => { live = false; };
  }, []);
  useEffect(() => { addImage('rx', () => svgRaster('rx', rxSvg(), 22, 22, scale)); setImagesV((x) => x + 1); }, []);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── the slower layers: shapes, trails, arcs (items change), rings (the view moves), range (data / prefs) ──
  const shapesLast = useRef<{ sig: string; v: ReturnType<typeof shapeFeatures> } | null>(null);
  /* ★★ 12-15 the shapes only see the zoom through their minZoom (shapeFeatures): they are made again when the zoom crosses
   *  one, not after every settled pan — 900 sea areas cost ~4 ms of building + signature on each (bench_native_maps.ts) */
  /* ★★★ 12-17 THE SHAPES FROM THEIR OWN ITEMS ONLY (7021, Air & Sea: ~900 sea areas made again and fingerprinted on EVERY
   *  data batch — any ship or aircraft moving changed `rest` — ~7 MB of garbage a batch, 42 MB/s). shapeFeatures reads only
   *  the items that carry a shape (their key and _sh): the same list (same keys, same _sh objects) = the same array, and
   *  the memo below does not run at all. */
  const shapeItemsPrev = useRef<TrackItem[]>([]);
  const shapeItems = useMemo(() => {
    const r = rest.filter((i) => i._sh && typeof i._sh === 'object'), o = shapeItemsPrev.current;
    if (r.length === o.length && r.every((x, i) => x === o[i] || (x.key === o[i].key && x._sh === o[i]._sh))) return o;
    shapeItemsPrev.current = r; return r;
  }, [rest]);
  const shapeMinZ = useMemo(() => [...new Set(shapeItems.map((i) => Number((i._sh as { minZoom?: unknown } | undefined)?.minZoom)).filter((z) => Number.isFinite(z)))], [shapeItems]);
  const shapeZoomKey = shapeMinZ.filter((mz) => (view.current?.zoom ?? 3) < mz - 1).join(',');
  const shapes = useMemo(() => {
    const v = shapeFeatures(shapeItems, sel, view.current?.zoom ?? 3);
    const sig = fcSig(v.fills, 1e-6) + '|' + fcSig(v.lines, 1e-6) + '|' + fcSig(v.points, 1e-6);
    const last = shapesLast.current;
    if (last && last.sig === sig) return last.v;
    shapesLast.current = { sig, v };
    return v;
  }, [shapeItems, sel, shapeZoomKey]);   // eslint-disable-line react-hooks/exhaustive-deps
  // ★★ 12-14 kept when unchanged, like the shapes (see the night's note): rebuilt per data batch, sent only on a change
  const keepSame = <T extends { features: any[] },>(ref: { current: { sig: string; v: T } | null }, v: T): T => {
    const sig = fcSig(v, 1e-6), last = ref.current;
    if (last && last.sig === sig) return last.v;
    ref.current = { sig, v }; return v;
  };
  const trailsLast = useRef<{ sig: string; v: any } | null>(null), arcsLast = useRef<{ sig: string; v: any } | null>(null);
  const trails = useMemo(() => keepSame(trailsLast, allTrailFeatures(rest, sel, p.tier.trailPts) as any), [rest, sel, p.tier.trailPts]);   // eslint-disable-line react-hooks/exhaustive-deps
  const rxFc = useMemo(() => rxFeature(p.rx), [p.rx?.lat, p.rx?.lon]);   // eslint-disable-line react-hooks/exhaustive-deps
  const selTrailFc = useMemo(() => selTrailFeature(selTrail), [selTrail]);
  const arcs = useMemo(() => keepSame(arcsLast, arcFeatures(rest, rx) as any), [rest, rx]);   // eslint-disable-line react-hooks/exhaustive-deps
  const rings = useMemo(() => (prefs.rings ? ringFeatures(rx, view.current) : { lines: EMPTY_FC, labels: EMPTY_FC }), [prefs.rings, rx, viewTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  //   ★★ 12-15 (Stuart, the mesh map: "the NM rings can stay but the ADSB pink ring is not required") the ADS-B RANGE
  //   outline belongs to the aircraft maps only; the NM rings stay on every map
  const adsbRange = p.kind == null || p.kind === 'airsea' || p.kind === 'avdata';
  const range = useMemo(() => (adsbRange && prefs.range ? rangeFeatures(rx, rangeData, prefs.rangeAll, liveRange.current) : EMPTY_FC), [adsbRange, prefs.range, prefs.rangeAll, rx, rangeData, liveV]);
  const [night, setNight] = useState(() => ({ type: 'Feature', properties: {}, geometry: { type: 'Polygon', coordinates: [nightRing(new Date())] } }) as GeoJSON.Feature);
  useEffect(() => { const t = setInterval(() => setNight({ type: 'Feature', properties: {}, geometry: { type: 'Polygon', coordinates: [nightRing(new Date())] } }), 60_000); return () => clearInterval(t); }, []);
  /* ★★★ 12-14 THE NIGHT AND THE SHAPES ARE SENT ONLY WHEN THEY CHANGE (Stuart's Mac: VibeSDR alone at 9 W zooming in). The
   *  night's whole-world polygon was a NEW object on every render — every build (5 a second zoomed in), every card tick —
   *  so MapLibre was handed it again, stringified, re-cut into tiles and redrawn each time; it changes once a minute. The
   *  sea areas / tracks / range rings (shapes) were rebuilt for every data batch and every settled move: now the previous
   *  object is kept when the drawing is the same (fcSig). */
  const nightFc = useMemo(() => ({ type: 'FeatureCollection', features: [night] }) as GeoJSON.FeatureCollection, [night]);
  const acTrailFc = useMemo(() => {
    if (!acTr || !sel) return null;
    const s = [...store.current.values()].find((x) => x.key === sel);
    return acTrail(acTr, s ? acWhere(s, Date.now(), false) : null);
  }, [acTr, sel, frame]);   // eslint-disable-line react-hooks/exhaustive-deps

  /* ★★★ 12-14 A TAP ON AN AIRCRAFT OVER A NAVTEX AREA PICKS THE AIRCRAFT (Stuart: "clicking on an aircraft over a navtex
   *  shipping area selects the shipping area more often than the aircraft"). The items' source sits above the aircraft's,
   *  so its press fired first and a sea area's polygon under the aircraft won. Now a point item hit wins as before; if
   *  only AREAS were hit, an aircraft within a finger's reach of the tap (±16 pt) is taken instead. */
  const pressItems = (ev: { features?: GeoJSON.Feature[]; point?: [number, number]; lngLat?: [number, number] }) => {
    /* ★★★ 12-14 (2nd pass, Stuart on 662: "still selecting the navtex area"): MapLibre hands a tap to the TOPMOST source with
     *  anything in a 44 pt box — the items' source, over the aircraft — and a sea area has a point of its own there. Now
     *  the NEAREST to the finger wins, aircraft or item: the aircraft within the same 44 pt box are asked for too. */
    const fs = ev.features ?? [], at = ev.point, ll = ev.lngLat, m = mapRef.current;
    const keyOf = (f?: GeoJSON.Feature) => { const k = (f?.properties as any)?.k; return typeof k === 'string' ? k : null; };
    const cosL = Math.cos(((ll?.[1] ?? 0) * Math.PI) / 180);
    const dist = (f: GeoJSON.Feature) => {
      if (!ll || f.geometry?.type !== 'Point') return Infinity;
      const c = (f.geometry as GeoJSON.Point).coordinates;
      return ((c[0] - ll[0]) * cosL) ** 2 + (c[1] - ll[1]) ** 2;
    };
    let item: string | null = null, itemD = Infinity;
    for (const f of fs) { const k = keyOf(f); if (!k) continue; const d = dist(f); if (item === null || d < itemD) { item = k; itemD = d; } }
    if (!m || !at) { if (item) activate(item); return; }
    const R = 22;
    m.queryRenderedFeatures([[at[0] - R, at[1] - R], [at[0] + R, at[1] + R]], { layers: ['nm-ac'] })
      .then((hits) => {
        let ac: string | null = null, acD = Infinity;
        for (const h of hits) { const k = keyOf(h); if (!k) continue; const d = dist(h); if (d < acD) { acD = d; ac = k; } }
        const k = ac && acD <= itemD ? ac : item ?? ac;
        if (k === item && item) activate(item); else choose(k);
      }, () => { if (item) activate(item); });
  };
  // ── THE AIRCRAFT'S CARD: adsblayer's popup, anchored to the aircraft (AcPopup) — the WebView's, not MapChrome's slot ──
  const [acCard, setAcCard] = useState<AcCardModel | null>(null);
  const [popAt, setPopAt] = useState<{ x: number; y: number } | null>(null);
  const [folded, setFolded] = useState(false);   // ★ stays folded for the next aircraft picked (the layer's cardMin)
  /** ★★ 12-14 an AIRCRAFT key — ADS-B and the datalink ones (HFDL, ACARS, VDL2) alike: every one in the aircraft store.
   *  It was "starts with adsb:", so an HFDL aircraft's card was made but never placed (Stuart: "HFDL has no card"). */
  const isAc = (k: string | null | undefined): boolean => { if (!k) return false; for (const x of store.current.values()) if (x.key === k) return true; return false; };
  const placePop = () => {
    const k = selRef.current, v = view.current;
    if (!k || !isAc(k) || !v) { setPopAt(null); return; }
    const sa = [...store.current.values()].find((x) => x.key === k);
    if (!sa) { setPopAt(null); return; }
    const w = acWhere(sa, Date.now(), pr.current.tier.animate), q = project(v, w.lat, w.lon);
    setPopAt((o) => (o && Math.abs(o.x - q.x) < 0.5 && Math.abs(o.y - q.y) < 0.5 ? o : { x: q.x, y: q.y }));
  };
  // ── THE ITEMS' CARD: the tracklayer's own .vtl-card, as the WebView draws it — in the room MapChrome gives it
  //    (__cardsArea: itemCardArea, below the top corners, clear of the chips and the LIST), not MapChrome's slot ──
  const [itemCard, setItemCard] = useState<{ key: string; html: string; f: string } | null>(null);
  const [area, setArea] = useState({ t: 10, r: 10, b: 10, l: 10 });
  /* ★★ 12-14 ON A WIDE MAP THE CARD OPENS BESIDE WHAT WAS TAPPED (Stuart, iPad / Mac: "the cards are not popping up near to
   *  where you clicked … they appear in random places"). The corner card suits a phone — everything is near the corner —
   *  but on a big window it can be a screen away. Wide (≥ 700 × 500): beside the item, right of it or left where there
   *  is no room, kept inside the chip-free area and following the item as the map moves. Narrow: the corner, as before. */
  const [itemAt, setItemAt] = useState<{ x: number; y: number } | null>(null);
  const itemH = useRef(160);
  const placeItem = () => {
    const k = selRef.current, v = view.current;
    const it = k ? rest.find((i) => i.key === k) as { lat?: number; lon?: number } | undefined : undefined;
    if (!it || !v || !Number.isFinite(it.lat) || !Number.isFinite(it.lon)) { setItemAt(null); return; }
    const q = project(v, it.lat as number, it.lon as number);
    setItemAt((o) => (o && Math.abs(o.x - q.x) < 0.5 && Math.abs(o.y - q.y) < 0.5 ? o : { x: q.x, y: q.y }));
  };
  useEffect(() => {
    p.onCard(null);   // ★ MapChrome's own card stays empty, as with the WebView (its page draws both cards itself)
    if (!sel) { setAcCard(null); setPopAt(null); setItemCard(null); return; }
    const s = [...store.current.values()].find((x) => x.key === sel);
    if (s) {
      setItemCard(null);
      setAcCard(acCardModel(s.a, s.hex, p.rx, { lat: s.fix.lat, lon: s.fix.lon }, p.imageBase ?? null));
      placePop();
      return;
    }
    setAcCard(null); setPopAt(null);
    const it = rest.find((i) => i.key === sel);
    setItemCard(it ? { key: sel, html: it._cd || '', f: it._f || '' } : null);
    placeItem();
  }, [sel, cardTick, rest]);   // eslint-disable-line react-hooks/exhaustive-deps
  // ★★★ 12-15 MapChrome hears the card open / shut (the item's or the aircraft's): with no room beside the LIST it folds under it
  const cardOpen = !!itemCard || !!acCard;
  useEffect(() => { pr.current.onMessage({ t: 'itemCard', open: cardOpen }); }, [cardOpen]);
  useEffect(() => () => pr.current.onMessage({ t: 'itemCard', open: false }), []);   // eslint-disable-line react-hooks/exhaustive-deps
  const itemCardView = () => {
    if (!itemCard) return null;
    const tr = itemCard.f ? trOk.current.get(itemCard.f) : undefined, W = size.current.w, H = size.current.h;
    const cw = Math.max(160, Math.min(340, W - area.r - area.l)), maxH = Math.max(120, H - area.t - area.b);
    let at: { top: number; right: number } = { top: area.t, right: area.r };
    if (itemAt && W >= 700 && H >= 500) {
      const lo = area.l, hi = W - area.r - cw, GAPX = 22;
      let x = itemAt.x + GAPX;
      if (x > hi) x = itemAt.x - GAPX - cw;                       // no room on the right: its left
      x = Math.max(lo, Math.min(hi, x));
      const h = Math.min(maxH, itemH.current);
      const y = Math.max(area.t, Math.min(H - area.b - h, itemAt.y - 28));
      at = { top: y, right: W - x - cw };
    }
    return (
      <View onLayout={(e) => { const h = e.nativeEvent.layout.height; if (h > 0 && Math.abs(h - itemH.current) > 1) { itemH.current = h; setItemAt((o) => (o ? { ...o } : o)); } }}
        style={[st.vtl, { top: at.top, right: at.right, width: cw,   /* ★ the page's card fills its max-width (its rows want it) */ maxHeight: maxH }]}
        accessibilityLabel={cardWords(itemCard.html) || cardTitle(itemCard.html)}>
        <ScrollView contentContainerStyle={st.vtlSc} bounces={false} automaticallyAdjustContentInsets={false} contentInsetAdjustmentBehavior="never">
          <HtmlCard html={itemCard.html} fileText={(f) => fileText.current.get(f) ?? null} />
          {tr && <Text accessibilityRole="button" onPress={() => p.onMessage({ t: 'trkTr', f: itemCard.f })}
            style={[st.trKey, tr.showing && st.trOn]}>{tr.busy ? 'TRANSLATING…' : tr.showing ? 'ORIGINAL' : 'TRANSLATE'}</Text>}
          {tr?.note ? <Text style={st.trNote}>{tr.note}</Text> : null}
          {/* ★★★ 12-15 ISM: the card's ROUTE / HEARD BY key (meshRouteButtonHtml — the page's .vmrBtn, a React Native key here) */}
          {cfg.routes && rtsRef.current.has(itemCard.key) && (() => {
            const lb = rtsRef.current.get(itemCard.key)?.label === 'HEARD BY' ? 'HEARD BY' : 'ROUTE', on = route?.key === itemCard.key;
            return <Text accessibilityRole="button" accessibilityState={{ selected: on }} onPress={() => trkRoute(itemCard.key)}
              style={[st.trKey, on && st.trOn]}>{on ? 'HIDE ' + lb : lb}</Text>;
          })()}
        </ScrollView>
        <Pressable onPress={() => choose(null)} style={st.vtlX} hitSlop={4} accessibilityRole="button" accessibilityLabel="Close">
          <Text style={st.vtlXt}>{'\u00d7'}</Text>
        </Pressable>
      </View>
    );
  };
  const choose = (k: string | null, tell = true) => {
    setSel(k);
    if (tell) pr.current.onMessage({ t: 'trkSel', key: k });
    if (k) { const it = rest.find((i) => i.key === k); if (it?._f) pr.current.onMessage({ t: 'trkCard', f: it._f, title: (it._lb || '').slice(0, 80) }); }
    if (cfg.legacy) return;
    // ★★★ 12-15 the page's onSelect (a tap on the map, the card closed): the selection holds the view (trkSelFit); ISM — another
    //   node or none clears the route, a node flies in (focus) and draws its ROUTE / HEARD BY lines (trkRouteOn)
    if (cfg.selHold) holdSel(k);
    if (cfg.routes && tell) {
      if (routeKey.current && k !== routeKey.current) trkRoute(null);
      if (k) { if (cfg.focusOnSelect) flyToItem(k); routeOn(k); }
    }
  };
  /* ★★★ 12-15 A SELECTION HOLDS THE VIEW (the page's trkSelFit, beta96 — Stuart's ISM recording: a node picked, then the next
   *  refresh glided back out): any selection pauses the auto fit until FIT, or until the selection is cleared (it resumes). */
  const held = useRef(false);
  const holdSel = (k: string | null) => {
    if (k) { if (auto.current !== 'off') { if (auto.current === 'on') { auto.current = 'paused'; tell(true); } held.current = true; } return; }
    if (!held.current) return;
    held.current = false;
    if (auto.current === 'paused') { auto.current = 'on'; az.current?.reset(); if (!snapOwns()) fitNow(); tell(true); }   // ★★★ 12-15 where AUTO is SNAP nothing else moves the camera
  };
  /** tracklayer focus(): fly in to the item at the kind's focus zoom at least (0.9 s) */
  const flyToItem = (k: string) => {
    const it = restRef.current.find((i) => i.key === k), v = view.current;
    if (!it || !Number.isFinite(it.lat) || !Number.isFinite(it.lon)) return;
    pause(); glide({ lat: it.lat, lon: it.lon }, Math.max(v?.zoom ?? 0, cfg.focusZoomGL), false, 900);
  };
  /** a box of points framed (MapLibre's fitBounds: pad pt round them, no closer than maxZoom) — a person's choice of view */
  const frame2 = (pts: Array<{ lat: number; lon: number }>, pad: number, maxZoom: number, ms: number) => {
    const v = view.current;
    if (!v || pts.length < 1) return;
    const cam = adsb().maths.cameraFor({ points: pts, rx: null, fit: true, w: Math.max(80, v.w), h: Math.max(80, v.h), pad, tileSize: 512, minZoom: 1.5, maxZoom });
    if (!cam) return;
    pause(); glide(cam.center, cam.zoom, false, ms);
  };
  /* ★★★ 12-15 A GATHERED MARKER ZOOMS IN (tracklayer activate): below the cluster zoom (or an always-group's pill) a tap on
   *  the one carrying the count frames it and its members instead of opening a card; anything else is chosen. */
  const activate = (k: string | null) => {
    const v = view.current, dc = decl.current;
    if (k && v && (!cfg.legacy || cfg.clusters) && dc) {
      const it = restRef.current.find((i) => i.key === k) as (TrackItem & { _cl?: unknown }) | undefined;
      const g = it ? cfg.clusterOf(it) : '';
      if (clusterZoomsIn(v, k, dc.heads, g, cfg.clusterZoomGL, cfg.clusterAlways)) {
        const keys = new Set([k, ...(dc.heads.get(k) ?? [])]);
        const pts = restRef.current.filter((i) => keys.has(i.key) && Number.isFinite(i.lat) && Number.isFinite(i.lon)).map((i) => ({ lat: i.lat, lon: i.lon }));
        frame2(pts, 90, cfg.clusterAlways.includes(g) ? Math.min(12, v.zoom + 2.5) : cfg.clusterZoomGL, pr.current.tier.animate ? 900 : 0);
        return;
      }
    }
    choose(k);
  };
  // ── ★★★ 12-15 ISM: THE MESH ROUTE (MESH_ROUTE_JS) — the selected node's ROUTE / HEARD BY lines, a hop every 300 ms ──
  const rtsRef = useRef<Map<string, MeshRoute>>(new Map());
  rtsRef.current = useMemo(() => (cfg.routes ? new Map(rest.filter((i) => (i as { _rt?: unknown })._rt).map((i) => [i.key, (i as unknown as { _rt: MeshRoute })._rt])) : new Map<string, MeshRoute>()), [rest, cfg.routes]);
  const routeKey = useRef<string | null>(null);
  const [route, setRoute] = useState<{ key: string; rt: MeshRoute } | null>(null);
  const [routeTick, setRouteTick] = useState(0);
  const trkRoute = (k: string | null) => {
    const had = routeKey.current, same = k != null && had === k;
    const rt = k != null && !same ? rtsRef.current.get(k) : undefined;
    routeKey.current = rt && k ? k : null;
    setRoute(rt && k ? { key: k, rt } : null);
    if (had !== routeKey.current) pr.current.onMessage({ t: 'trkRoute', key: routeKey.current });
    // ★ the view: the WHOLE PATH, a moment after the press so it follows (and replaces) the fly to the node
    if (rt) { const pts = meshRouteFitPts(rt); if (pts.length > 1) setTimeout(() => { if (routeKey.current === k) frame2(pts, 48, 10, pr.current.tier.animate ? 800 : 0); }, 60); }
  };
  /** b98-2 the lines come with the card: a node newly chosen draws its lines at once */
  const routeOn = (k: string) => { if (routeKey.current !== k && rtsRef.current.has(k)) trkRoute(k); };
  useEffect(() => {
    const n = meshRouteTicks(route?.rt ?? null);
    if (!n) { setRouteTick(0); return; }
    if (!pr.current.tier.animate) { setRouteTick(n); return; }   // ★ reduce motion / a low tier: drawn at once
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
  /** ★★★ 12-15 a row chosen before its item was on the map (the APRS box, a gallery's DSC row): focused when it arrives */
  const wantFocus = useRef<string | null>(null);
  const api = useRef<NativeTrackHandle | null>(null);
  useEffect(() => {
    const k = wantFocus.current;
    if (!k || !rest.some((i) => i.key === k && Number.isFinite(i.lat) && Number.isFinite(i.lon))) return;
    wantFocus.current = null;
    setTimeout(() => api.current?.call('__trkFocus', k), 80);
  }, [rest]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE CAMERA: the shared auto fit (FIT TO's layer + the receiver), ADS-B's hysteresis, a person's move pauses it ──
  const inset = () => {
    const o = obst.current;
    if (!o || !size.current.w) return { l: 0, r: 0, t: 0, b: 0 };
    const i = adsb().maths.insetFor({ corner: 'bottom-left', w: o.w, h: o.h }, size.current.w, size.current.h);
    return { l: i.l, r: i.r, t: i.t, b: i.b };
  };
  const target = () => {
    const q = pr.current, v = view.current;
    if (!v) return null;
    // ★ each aircraft in its own FIT TO group (the item's _fg — 'adsb' or 'datalink', mapChrome fitGroupOf), at its live fix
    //   (an aircraft is only ever one of those two: any other tag is read as 'adsb', so it is never left out of the fit)
    const fg = new Map(q.items.filter((i) => i._adsb).map((i) => { const g = (i as { _fg?: string })._fg; return [i.key, g === 'datalink' ? 'datalink' : 'adsb']; }));
    const ac = [...store.current.values()].map((s) => ({ key: s.key, lat: s.fix.lat, lon: s.fix.lon, _fg: fg.get(s.key) ?? 'adsb' } as any));
    const g = group.current;
    const pts = fitPoints([...ac, ...restRef.current] as TrackItem[], g === 'all' ? '' : g, q.rx);
    if (!pts.length) return null;
    const ins = inset();
    const cam = fitCamera(pts, q.rx, v.w, v.h, ins);
    if (!cam) return null;
    // ★ the view's centre sits off the box's by half the inset
    const M = adsb().maths, ws = 512 * Math.pow(2, cam.zoom), c = M.merc(cam.center.lat, cam.center.lon);
    const cc = M.unmerc(c.x - (ins.l - ins.r) / 2 / ws, c.y - (ins.t - ins.b) / 2 / ws);
    return { center: { lat: cc.lat, lon: cc.lon }, zoom: cam.zoom, pts };
  };
  const glide = (center: { lat: number; lon: number }, zoom: number, jump = false, ms = GLIDE_MS) => {
    busyUntil.current = Date.now() + (jump ? 100 : ms + 100);
    const c = camRef.current;
    if (!c) return;
    if (jump) c.jumpTo({ center: [center.lon, center.lat], zoom });
    else c.easeTo({ center: [center.lon, center.lat], zoom, duration: pr.current.tier.animate ? ms : 0, easing: 'ease' });
  };
  const fitNow = () => { const t = target(); if (t) { glide(t.center, t.zoom - HYST.slack, firstFit.current); firstFit.current = false; az.current?.reset(); } };
  useEffect(() => {
    const t = setInterval(() => {
      const v = view.current;
      if (!v || auto.current !== 'on') return;
      if (snapOwns() && !firstFit.current) return;   // ★★★ 12-15 SNAP owns the camera here: only the opening frame is the auto fit's
      const tg = target();
      if (!tg) return;
      if (firstFit.current) { fitNow(); return; }
      if (!az.current) az.current = new (adsb().maths.AutoZoom)(HYST);
      const cur = { center: { lat: v.lat, lon: v.lon }, zoom: v.zoom };
      const outside = adsb().maths.anyOutside(tg.pts, cur, v.w, v.h, 24, 512);
      const go = az.current.decide(Date.now(), cur, tg, outside, v.w, v.h, 512, Date.now() < busyUntil.current);
      if (go) glide(go.center, go.zoom);
    }, 1000);
    return () => clearInterval(t);
    // ★ ONE interval for the map's life: keyed on the items it was re-made every report (1 Hz) and, racing its own
    //   restart, often never fired — the fit stalled (simulator, 300 aircraft). It reads the items through restRef.
  }, []);   // eslint-disable-line react-hooks/exhaustive-deps
  const pause = () => { if (auto.current === 'on') { auto.current = 'paused'; tell(true); } };
  /** ★★★ 12-15 SNAP's framing (the UberSDR HFDL map's camFor): the points, clear of the LIST's corner, no closer than maxZoom */
  const snapCam = (pts: Array<{ lat: number; lon: number }>, pad: number, maxZoom: number) => {
    const v = view.current;
    if (!v) return null;
    const ins = inset(), M = adsb().maths;
    const cam = M.cameraFor({ points: pts, rx: null, fit: true, w: Math.max(80, v.w - ins.l - ins.r), h: Math.max(80, v.h - ins.t - ins.b), pad, tileSize: 512, minZoom: 1.5, maxZoom });
    if (!cam) return null;
    const ws = 512 * Math.pow(2, cam.zoom), c = M.merc(cam.center.lat, cam.center.lon);
    const cc = M.unmerc(c.x - (ins.l - ins.r) / 2 / ws, c.y - (ins.t - ins.b) / 2 / ws);
    return { center: { lat: cc.lat as number, lon: cc.lon as number }, zoom: cam.zoom as number };
  };
  /** ★★★ 12-15 a new latest position: fly to it (MapLibre's own ease, the UberSDR map's 0.9 s) when allowed, then ring */
  const snapGo = (c: SnapCand, fly: boolean, stay = false) => {
    if (snapRingT.current) clearTimeout(snapRingT.current);
    const ring = () => setSnapRing({ seq: Date.now(), c });
    if (!fly || !view.current) { ring(); return; }
    const f = snapFrame(c);
    let center = f.at, zoom = f.zoom;
    if (f.pts) { const cam = snapCam(f.pts, HFDL_PAD_PT, f.maxZoom); if (cam) { center = cam.center; zoom = cam.zoom; } }
    const ms = pr.current.tier.animate ? f.ms : 0;
    if (snapHomeT.current) { clearTimeout(snapHomeT.current); snapHomeT.current = null; }
    const v0 = view.current;
    snapHome.current.leave(v0 ? { center: { lat: v0.lat, lon: v0.lon }, zoom: v0.zoom } : null);
    if (stay) snapHomeOff();   // ★ the PILL pressed: they asked to see it — it stays
    snapFlyUntil.current = Date.now() + ms + 150;
    glide(center, zoom, false, ms);
    snapRingT.current = setTimeout(() => { ring(); snapHomeSoon(); }, ms ? ms + 100 : 0);
  };
  /** ★★ 12-16 SNAP_FOCUS_MS after landing: back to the view the first flight left — unless a hand moved the map since */
  const snapHomeSoon = () => {
    const H = snapHome.current;
    H.landed(Date.now());
    const due = H.dueIn(Date.now());
    if (due == null) return;
    if (snapHomeT.current) clearTimeout(snapHomeT.current);
    snapHomeT.current = setTimeout(() => {
      snapHomeT.current = null;
      if (snapTr.current.held(Date.now()) || !snapOnRef.current) { H.touch(); return; }
      const h = H.take();
      if (!h) return;
      const ms = pr.current.tier.animate ? SNAP_BOX_MS : 0;
      snapFlyUntil.current = Date.now() + ms + 150;
      glide(h.center, h.zoom, false, ms);
    }, due);
  };

  // ── what the MAP CARDS read back (the page's cardsTell) ──
  const sig = useRef('');
  const tell = (force = false) => {
    const v = view.current;
    // ★★★ 12-21 where there is something to follow: TWO keys — snap = the follow key's state, auto = the fit key's (lit only
    //    while the fit is the chosen owner), choice + kinds for their words
    const sn = snapMode() ? (snapOnRef.current ? 'on' : 'off') : null;
    const fitState = sn ? (choiceRef.current === 'fit' ? auto.current : 'off') : auto.current;
    const o = { t: 'cardsState', auto: fitState, aircraft: cfg.acKeys, ...(sn ? { snap: sn, choice: choiceRef.current, snapKinds: { ...snapKindsRef.current } } : {}), rings: !!prefs.rings, range: !!prefs.range, rangeOffered: !!rangeData || liveRange.current.n > 0,
                labels: prefs.labels !== false, mpp: v ? Math.round(mppOf(v) * 100) / 100 : 0 };
    const s = JSON.stringify(o);
    if (!force && s === sig.current) return;
    sig.current = s; pr.current.onMessage(o);
  };
  useEffect(() => { tell(true); }, [prefs.rings, prefs.range, prefs.labels, rangeData, liveV > 0, choice, snapAny, snapKinds]);   // eslint-disable-line react-hooks/exhaustive-deps
  const legendOn = useRef(false);
  const sendLegend = () => {
    const ac = () => airSeaLegend(!!prefs.rangeAll, !!prefs.range && (!!rangeData || liveRange.current.n > 0));
    // ★★★ 12-15 the kind's own KEY (the page's #legbody, trackLegend.ts), then the ADS-B layer's where it draws (avdata)
    pr.current.onMessage({ t: 'legend', items: cfg.legacy ? ac() : [...trackLegendItems(cfg.kind), ...(cfg.acKeys ? ac() : [])] });
  };
  useEffect(() => { if (legendOn.current) sendLegend(); }, [prefs.rangeAll, prefs.range, rangeData, liveV > 0]);   // eslint-disable-line react-hooks/exhaustive-deps
  const setPrefs = (patch: Partial<AdsbMapPrefs>) => pr.current.onMessage({ t: 'adsbPrefs', prefs: { ...pr.current.adsbPrefs, ...patch } });

  // ── THE BRIDGE: the page's function names ──
  useImperativeHandle(ref, () => (api.current = {
    call: (fn: string, ...a: unknown[]) => {
      const v = view.current;
      switch (fn) {
        case '__cardsCtl': {
          const k = String(a[0]);
          if ((k === 'auto' || k === 'snap') && snapMode()) {   // ★★★ 12-21 the two keys: AUTO · fit to … ('auto') and AUTO · latest ('snap')
            const c = autoChoicePress(choiceRef.current, k === 'snap' ? 'snap' : 'fit');
            choiceRef.current = c; snapOnRef.current = c === 'snap'; setChoice(c);
            AsyncStorage.setItem(SNAP_STORE, autoChoiceStore(c)).catch(() => {});
            if (c !== 'snap') snapHomeOff();   // ★ not following: no going home
            if (c === 'fit') { auto.current = 'on'; held.current = false; az.current?.reset(); fitNow(); }
            tell(true);
          }
          else if (k === 'auto') { auto.current = auto.current === 'on' ? 'off' : 'on'; if (auto.current === 'on') { az.current?.reset(); fitNow(); } }
          else if (k === 'fit') { auto.current = 'on'; held.current = false; fitNow(); }   // ★ where AUTO is SNAP: a one-off frame
          else if (k === 'centre') { const rx = pr.current.rx; if (rx && v) { pause(); glide(rx, v.zoom); } }
          else if (k === 'rings') setPrefs({ rings: !prefs.rings });
          else if (k === 'range') setPrefs({ range: !prefs.range });
          else if (k === 'labels') setPrefs({ labels: !prefs.labels });
          tell(true); return;
        }
        case '__cardsZoom': if (v) { pause(); camRef.current?.zoomTo(Math.max(0, Math.min(14, v.zoom + (Number(a[0]) > 0 ? 1 : -1))), { duration: 300 }); } return;
        case '__trkFocus': case '__ndbFocus': {
          const k = String(a[0] ?? '');
          if (fn === '__ndbFocus') { const b = pr.current.ndb?.beacons.find((x) => x.key === k); if (b) { setNdbSel(k); pause(); glide(b, Math.max(v?.zoom ?? 0, cfg.focusZoomGL)); } return; }
          const s = [...store.current.values()].find((x) => x.key === k);
          const at = s ? acWhere(s, Date.now(), pr.current.tier.animate) : rest.find((i) => i.key === k);
          choose(k, false);
          if (!at) { if (!cfg.legacy) wantFocus.current = k; return; }   // ★★★ 12-15 the page's trkWantFocus: found when it comes
          if (cfg.routes) routeOn(k);   // ★★★ b98-2 a row's node: its lines too
          if (s) {
            // ★ an aircraft: adsblayer focus() — its card opens where it is; the map pans (same zoom) only if it is
            //   within 40 px of an edge or past it, and that pan is a person's choice of view, so auto pauses
            if (v) { const q = project(v, at.lat, at.lon); if (Math.abs(q.x - v.w / 2) > v.w / 2 - 40 || Math.abs(q.y - v.h / 2) > v.h / 2 - 40) { pause(); glide({ lat: at.lat, lon: at.lon }, v.zoom); } }
            return;
          }
          // ★ an item: tracklayer focus() — fly to it at the focus zoom at least (0.9 s on the page; Air & Sea's own glide kept)
          pause(); glide({ lat: at.lat, lon: at.lon }, Math.max(v?.zoom ?? 0, cfg.focusZoomGL), false, cfg.legacy ? GLIDE_MS : 900);
          return;
        }
        case '__trkRoute': if (cfg.routes) trkRoute(a[0] == null ? null : String(a[0])); return;   // ★★★ 12-15 the LIST's ROUTE key
        case '__ndbSelect': setNdbSel(String(a[0] ?? '')); return;
        case '__trkSelect': choose(typeof a[0] === 'string' && a[0] ? a[0] : null); return;
        case '__cardShut': choose(null); return;   // ★★★ 12-15 the folded LIST's chip pressed: the card gives way
        case '__trkListW': { const w = Number(a[0]) || 0, h = Number(a[1]) || 0; obst.current = w > 0 && h > 0 ? { w: w + 20, h: h + 20 } : null;
          setListFoot((o) => (o.w === w && o.h === h ? o : { w, h })); return; }
        case '__cardsFitTo': group.current = String(a[0] ?? ''); az.current?.reset(); if (auto.current === 'on' && !snapOwns()) fitNow(); return;
        case '__trkFit': auto.current = 'on'; held.current = false; fitNow(); tell(true); return;
        case '__trkProfile': if (typeof a[0] === 'string') setProfile(a[0]); return;
        case '__trkNote': setNote(String(a[0] ?? '')); return;
        case '__cardsKey': legendOn.current = !!a[0]; if (a[0]) sendLegend(); return;
        case '__legCheck': if (Number(a[0]) === 0) setPrefs({ rangeAll: !prefs.rangeAll }); return;
        case '__credits': void mapRef.current?.showAttribution().catch(() => {}); return;
        case '__trkCardText': fileText.current.set(String(a[0]), String(a[1] ?? '')); setCardTick((x) => x + 1); return;
        case '__trkCardTrOk': { const f = String(a[0]); trOk.current.set(f, { words: String(a[1] ?? ''), showing: false, busy: false, note: '' }); setCardTick((x) => x + 1); return; }
        case '__trkCardTr': {
          const f = String(a[0]), cur = trOk.current.get(f) ?? { words: '', showing: false, busy: false, note: '' };
          if (a[1] != null) fileText.current.set(f, String(a[1]));
          trOk.current.set(f, { ...cur, note: String(a[2] ?? ''), showing: !!a[3], busy: !!a[4] }); setCardTick((x) => x + 1); return;
        }
        case '__cardsArea': setArea({ t: Math.max(0, Number(a[0]) || 0), r: Math.max(0, Number(a[1]) || 0), b: Math.max(0, Number(a[2]) || 0), l: Math.max(0, Number(a[3]) || 0) }); return;
        default: return;   // __cardsBr / __trkCamera / __trkRoute: the native frame needs none
      }
    },
  }));

  // ── the first seconds: the JS thread's frames while the map settles (one step down if it struggles) ──
  const checked = useRef(false);
  const startCheck = () => {
    if (checked.current) return;
    checked.current = true;
    const ivs: number[] = []; let last = 0, t0 = 0, raf = 0;
    const step = (t: number) => {
      if (last) ivs.push(t - last);
      last = t; if (!t0) t0 = t;
      if (t - t0 < 5000) raf = requestAnimationFrame(step);
      else if (frameVerdict(ivs) === 'slow') pr.current.onSlow();
    };
    setTimeout(() => { raf = requestAnimationFrame(step); }, 1500);
    return () => cancelAnimationFrame(raf);
  };

  const onRegion = (e: any, done: boolean) => {
    const s = e?.nativeEvent ?? e;
    if (!s?.center) return;
    if (s.userInteraction) { userAt.current = Date.now(); pause(); snapTr.current.touch(Date.now()); snapHomeOff(); }   // ★★★ 12-15 a hand on the map holds SNAP
    view.current = { lat: s.center[1], lon: s.center[0], zoom: s.zoom, w: size.current.w, h: size.current.h };
    movingAt.current = done ? 0 : Date.now();   // ★★ 12-14 the camera is moving: the clock's builds wait (see the clock)
    if (isAc(selRef.current)) placePop();   // ★ the card rides the camera with its aircraft
    else if (selRef.current) placeItem();    // ★★ 12-14 and an item's, where it is anchored (a wide map)
    if (done) {
      if (!cfg.legacy || cfg.clusters) forceLabels.current = true;
      build();   // ★★ 12-14 a settled move draws at once (the view's own aircraft / items — zoomed in they are kept to it)
      setViewTick((x) => x + 1); tell();
      setTimeout(readCities, 250);
      const vb = padBox(view.current);
      if (cfg.seaView) pr.current.onMessage({ t: 'trkView', b: vb.map((x) => Math.round(x / 2) * 2) });   // ★ 12-15 the shipping maps' only
    }
  };

  if (!style) return <View style={StyleSheet.absoluteFill} />;
  return (
    <View style={StyleSheet.absoluteFill} onLayout={(e) => { size.current = { w: e.nativeEvent.layout.width, h: e.nativeEvent.layout.height }; if (view.current) { view.current.w = size.current.w; view.current.h = size.current.h; } }}>
      <MLMap ref={mapRef} style={StyleSheet.absoluteFill} mapStyle={geoJsonOf(style)} preferredFramesPerSecond={mapFps} attribution={false} logo={false} compass={false}
        touchRotate={false} touchPitch={false}
        onDidFailLoadingMap={() => p.onFail('map failed to load')}
        onDidFinishLoadingMap={() => { startCheck(); setTimeout(() => pr.current.onReady?.(), 0); mapRef.current?.getViewState().then((vs) => onRegion({ center: vs.center, zoom: vs.zoom }, true), () => {}); }}
        onRegionIsChanging={(e) => onRegion(e, false)}
        onRegionDidChange={(e) => onRegion(e, true)}
        onPress={() => { if (selRef.current) choose(null); setNdbSel(''); pr.current.onMessage({ t: 'mapTap' }); }}>
        <Camera ref={camRef} initialViewState={p.rx ? { center: [p.rx.lon, p.rx.lat], zoom: 5 } : { center: [0, 45], zoom: 2 }} minZoom={1} maxZoom={14} />
        <Images images={images.current as any} />
        <Src id="vs-night" data={nightFc}>
          <Lyr id="vs-night" type="fill" beforeId={firstSymbol} paint={{ 'fill-color': '#000', 'fill-opacity': 0.28, 'fill-antialias': false }} />
        </Src>
        <Src id="nm-shape-f" data={shapes.fills}>
          <Lyr id="nm-shape-fill" type="fill" paint={{ 'fill-color': ['get', 'c'], 'fill-opacity': ['get', 'fo'] }} />
        </Src>
        <Src id="nm-shape-l" data={shapes.lines}>
          <Lyr id="nm-shape-line" type="line" filter={['==', ['get', 'd'], 0]} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'] }} />
          <Lyr id="nm-shape-dash" type="line" filter={['==', ['get', 'd'], 1]} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'], 'line-dasharray': [4, 4] }} />
        </Src>
        <Src id="nm-shape-p" data={shapes.points}>
          <Lyr id="nm-shape-pt" type="circle" paint={{ 'circle-radius': 3, 'circle-color': ['get', 'c'], 'circle-opacity': ['get', 'o'] }} />
        </Src>
        <Src id="nm-range" data={range}>
          <Lyr id="nm-range-fill" type="fill" filter={['==', ['get', 'k'], 'w']} paint={{ 'fill-color': T.range, 'fill-opacity': 0.09 }} />
          <Lyr id="nm-range-all" type="line" filter={['==', ['get', 'k'], 'a']} layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-color': T.range, 'line-width': 1.5, 'line-opacity': 0.85, 'line-dasharray': [0.1, 3] }} />
          <Lyr id="nm-range-line" type="line" filter={['==', ['get', 'k'], 'w']} layout={{ 'line-join': 'round' }} paint={{ 'line-color': T.range, 'line-width': 3, 'line-opacity': 0.95 }} />
          <Lyr id="nm-range-lbl" type="symbol" filter={['==', ['get', 'k'], 'l']}
            layout={{ 'symbol-placement': 'line', 'symbol-spacing': 280, 'text-field': ['get', 't'], 'text-font': FONT, 'text-size': 11, 'text-letter-spacing': 0.08,
                      'text-keep-upright': true, 'text-offset': [0, -0.9], 'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': T.range, 'text-halo-color': T.halo, 'text-halo-width': 1.4 }} />
        </Src>
        <Src id="nm-rings" data={rings.lines}>
          <Lyr id="nm-rings" type="line" paint={{ 'line-color': T.ring, 'line-width': 1, 'line-dasharray': [4, 6] }} />
        </Src>
        <Src id="nm-ringlbl" data={rings.labels}>
          <Lyr id="nm-ringlbl" type="symbol"
            layout={{ 'text-field': ['get', 't'], 'text-font': FONT, 'text-size': 10, 'text-anchor': ['get', 'a'] as any,
                      'text-offset': ['match', ['get', 'a'], 'bottom', ['literal', [0, -0.3]], 'top', ['literal', [0, 0.3]], 'left', ['literal', [0.4, 0]], ['literal', [-0.4, 0]]] as any,
                      'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': T.ringLbl, 'text-halo-color': T.halo, 'text-halo-width': 1.2 }} />
        </Src>
        <Src id="nm-arcs" data={arcs}>
          <Lyr id="nm-arcs" type="line" paint={{ 'line-color': '#9fd8ff', 'line-width': 1.2, 'line-opacity': 0.35 }} />
        </Src>
        <Src id="nm-alltrails" data={trails}>
          <Lyr id="nm-alltrails-case" type="line" layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-color': '#000', 'line-opacity': 0.55, 'line-width': ['case', ['==', ['get', 's'], 1], 6.5, 4] }} />
          <Lyr id="nm-alltrails" type="line" layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-color': ['get', 'c'], 'line-width': ['case', ['==', ['get', 's'], 1], 4.5, 2] }} />
        </Src>
        <Src id="nm-seltrail" data={selTrailFc}>
          <Lyr id="nm-seltrail" type="line" paint={{ 'line-color': '#ffd34d', 'line-width': 2.5, 'line-opacity': 0.85, 'line-dasharray': [3, 2] }} />
        </Src>
        <Src id="nm-actrail" data={acTrailFc?.fc ?? EMPTY_FC} lineMetrics>
          <Lyr id="nm-actrail-glow" type="line" layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-width': 9, 'line-blur': 6, 'line-opacity': 0.35, 'line-gradient': (acTrailFc?.gradient ?? ['interpolate', ['linear'], ['line-progress'], 0, 'rgba(0,0,0,0)', 1, 'rgba(0,0,0,0)']) as any }} />
          <Lyr id="nm-actrail" type="line" layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-width': 3, 'line-gradient': (acTrailFc?.gradient ?? ['interpolate', ['linear'], ['line-progress'], 0, 'rgba(0,0,0,0)', 1, 'rgba(0,0,0,0)']) as any }} />
        </Src>
        <Src id="nm-actrail-gap" data={acTrailFc?.gaps ?? EMPTY_FC}>
          <Lyr id="nm-actrail-gap" type="line" layout={{ 'line-cap': 'butt', 'line-join': 'round' }} paint={{ 'line-width': 2, 'line-color': ['get', 'c'], 'line-opacity': 0.8, 'line-dasharray': [2, 2] }} />
        </Src>
        {frame?.nb && (
          <>
            <Src id="nm-ndb-u" data={frame.nb.u}>
              <Lyr id="nm-ndb-u" type="circle" paint={{ 'circle-radius': 2.5, 'circle-color': 'rgba(170,170,170,0.55)' }} />
              <Lyr id="nm-ndb-ulbl" type="symbol" minzoom={7} layout={{ 'text-field': ['get', 'i'], 'text-font': FONT, 'text-size': 9, 'text-offset': [0, 0.9], 'text-anchor': 'top' }}
                paint={{ 'text-color': 'rgba(190,190,190,0.7)', 'text-halo-color': T.halo, 'text-halo-width': 1 }} />
            </Src>
            <Src id="nm-ndb" data={frame.nb.b} onPress={(e) => { e.stopPropagation(); const k = String((e.nativeEvent.features?.[0]?.properties as any)?.k ?? ''); setNdbSel(k); p.onMessage({ t: 'ndbSel', key: k }); }}>
              <Lyr id="nm-ndb-sel" type="circle" filter={['==', ['get', 'k'], ndbSel]} paint={{ 'circle-radius': 13, 'circle-color': 'rgba(255,229,102,0.10)', 'circle-stroke-color': 'rgba(255,229,102,0.85)', 'circle-stroke-width': 1.5, 'circle-translate': [8, 0] }} />
              <Lyr id="nm-ndb-icons" type="symbol" layout={{ 'icon-image': ['get', 'img'], 'icon-anchor': 'left', 'icon-offset': [-9, 0], 'icon-allow-overlap': true, 'icon-ignore-placement': true, 'symbol-sort-key': ['get', 'z'] }} />
              <Lyr id="nm-ndb-lbl" type="symbol" layout={{ 'text-field': ['get', 'l'], 'text-font': FONT, 'text-size': 11, 'text-anchor': 'top', 'text-offset': [0.6, 0.9], 'text-allow-overlap': false, 'symbol-sort-key': ['get', 'z'] }}
                paint={{ 'text-color': ['case', ['get', 'st'], 'rgba(255,214,120,0.55)', '#ffd27a'], 'text-halo-color': T.halo, 'text-halo-width': 1.2 }} />
            </Src>
          </>
        )}
        <Src id="nm-ac" data={frame?.ac ?? EMPTY_FC} onPress={(e) => { e.stopPropagation(); const k = (e.nativeEvent.features?.[0]?.properties as any)?.k; if (typeof k === 'string') choose(k); }}>
          <Lyr id="nm-ac" type="symbol"
            layout={{ 'icon-image': ['get', 'img'], 'icon-rotate': ['get', 'rot'], 'icon-rotation-alignment': 'map', 'icon-allow-overlap': true, 'icon-ignore-placement': true, 'symbol-sort-key': ['get', 'z'] }} />
          <Lyr id="nm-ac-lbl" type="symbol" filter={['has', 'lbl']}
            layout={{ 'text-field': ['format', ['get', 'lbl'], {}, ['coalesce', ['get', 'al'], ''], { 'text-color': ['coalesce', ['get', 'alc'], T.label] }] as any,
                      'text-font': FONT, 'text-size': 10, 'text-line-height': 1.15, 'text-anchor': 'left', 'text-justify': 'left', 'text-offset': [1.25, 0],
                      'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': T.label, 'text-halo-color': T.halo, 'text-halo-width': 1.2 }} />
        </Src>
        {/* ★ ABOVE the aircraft, as on the WebView (the tracklayer's markers sit over the map's canvas), and the receiver's
            house over them all */}
        <Src id="nm-items" data={frame?.it ?? EMPTY_FC} onPress={(e) => { e.stopPropagation(); pressItems(e.nativeEvent); }}>
          <Lyr id="nm-items" type="symbol" filter={['has', 'img']}
            layout={{ 'icon-image': ['get', 'img'], 'icon-rotate': ['get', 'rot'], 'icon-rotation-alignment': 'map', 'icon-allow-overlap': true, 'icon-ignore-placement': true, 'symbol-sort-key': ['get', 'rk'] }}
            paint={{ 'icon-opacity': ['get', 'op'] }} />
          <Lyr id="nm-items-lbl" type="symbol" filter={['all', ['has', 'lb'], ['==', ['get', 'L'], 1]]}
            layout={{ 'text-field': ['get', 'lb'], 'text-font': FONT_B, 'text-size': 10.5, 'text-anchor': ['get', 'la'] as any, 'text-offset': ['array', 'number', 2, ['get', 'lo']] as any, 'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': '#e8eef5', 'text-halo-color': '#000', 'text-halo-width': 1.4 }} />
        </Src>
        {/* ★★★ 12-15 the gathered markers' counts (.vtl-cl) — over the icons */}
        {(!cfg.legacy || cfg.clusters) && (
          <Src id="nm-items-cl" data={frame?.cl ?? EMPTY_FC}>
            <Lyr id="nm-items-cl" type="symbol"
              layout={{ 'icon-image': ['get', 'img'], 'icon-offset': ['array', 'number', 2, ['get', 'off']] as any, 'icon-allow-overlap': true, 'icon-ignore-placement': true,
                        'text-field': ['get', 't'], 'text-font': FONT_B, 'text-size': 10, 'text-offset': ['array', 'number', 2, ['get', 'toff']] as any,
                        'text-allow-overlap': true, 'text-ignore-placement': true }}
              paint={{ 'text-color': '#111111' }} />
          </Src>
        )}
        {/* ★★★ 12-15 ISM: the node's ROUTE / HEARD BY (MESH_ROUTE_JS) — lines, arrowheads, hop badges, over the nodes */}
        {cfg.routes && (
          <>
            <Src id="nm-route-l" data={routeFc.lines}>
              <Lyr id="nm-route-solid" type="line" filter={['==', ['get', 'd'], 0]} layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'] }} />
              <Lyr id="nm-route-dash" type="line" filter={['==', ['get', 'd'], 1]} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'], 'line-dasharray': [8 / 3, 2] }} />
              <Lyr id="nm-route-gap" type="line" filter={['==', ['get', 'd'], 2]} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'], 'line-dasharray': [1, 3.5] }} />
            </Src>
            <Src id="nm-route-a" data={routeFc.arrows}>
              <Lyr id="nm-route-a" type="symbol" layout={{ 'icon-image': ['get', 'img'], 'icon-rotate': ['get', 'rot'], 'icon-rotation-alignment': 'map', 'icon-allow-overlap': true, 'icon-ignore-placement': true }}
                paint={{ 'icon-opacity': ['get', 'op'] }} />
            </Src>
            <Src id="nm-route-b" data={routeFc.badges}>
              <Lyr id="nm-route-b" type="symbol"
                layout={{ 'icon-image': ['get', 'img'], 'icon-offset': ['array', 'number', 2, ['get', 'off']] as any, 'icon-allow-overlap': true, 'icon-ignore-placement': true,
                          'text-field': ['get', 't'], 'text-font': FONT_B, 'text-size': 10, 'text-offset': ['array', 'number', 2, ['get', 'toff']] as any,
                          'text-allow-overlap': true, 'text-ignore-placement': true }}
                paint={{ 'text-color': ['get', 'tc'] }} />
            </Src>
          </>
        )}
        {/* ★★★ 12-15 SNAP: the latest's glow and the arrival rings, under the receiver's house */}
        {cfg.snap && <SnapGlow latest={snapLatest} ring={snapRing} animate={p.tier.animate} flying={snapFlying} />}
        <Src id="nm-rx" data={rxFc}>
          <Lyr id="nm-rx" type="symbol" layout={{ 'icon-image': 'rx', 'icon-anchor': 'bottom', 'icon-allow-overlap': true, 'icon-ignore-placement': true }} />
        </Src>
      </MLMap>
      {itemCardView()}
      {acCard && <AcPopup model={acCard} at={popAt} mapW={size.current.w} mapH={size.current.h} folded={folded} area={area}
        onFold={() => setFolded((f) => !f)} onClose={() => choose(null)} />}
      {!!note && <View pointerEvents="none" style={st.note}><Text style={st.noteTxt}>{note}</Text></View>}
      {/* ★★ the tier's ceiling, said on the map — never a silent cut (the lists keep every row) */}
      {!!budgetShown && <View pointerEvents="none" style={[st.note, { top: note ? 92 : 56 }]}><Text style={st.noteTxt}>{budgetShown}</Text></View>}
      {/* ★★★ 12-15 SNAP's latest pill at the foot — a tap flies there and opens its card */}
      {cfg.snap && snapLatest && (
        <SnapPill latest={snapLatest} mapW={size.current.w}
          place={snapPillPlace({ mapW: size.current.w, mapH: size.current.h, listW: listFoot.w, listH: listFoot.h, insets: p.insets ?? { top: 0, bottom: 0, left: 0, right: 0 } })}
          onPress={() => { const c = snapLatest; snapGo(c, true, true); choose(c.key); }} />
      )}
    </View>
  );
});
export default React.memo(NativeTrackMap);

/** The view's box [s, w, n, e], padded by half a screen each way (the page's trkView, the _vb test). */
function padBox(v: MapView): [number, number, number, number] {
  const M = adsb().maths, ws = 512 * Math.pow(2, v.zoom), c = M.merc(v.lat, v.lon);
  const a = M.unmerc(c.x - v.w / ws, c.y - v.h / ws), b = M.unmerc(c.x + v.w / ws, c.y + v.h / ws);
  return [Math.max(-85, b.lat), Math.max(-180, a.lon), Math.min(85, a.lat), Math.min(180, b.lon)];
}

const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });
const st = StyleSheet.create({
  // ★ tracklayer .vtl-card (+ the app's WebView overrides: its room, the 40 pt ×): the same frame, colours and type
  vtl: { position: 'absolute', backgroundColor: 'rgba(10,14,20,0.94)', borderWidth: 1, borderColor: '#2c3a4a', borderRadius: 8, overflow: 'hidden',
         shadowColor: '#000', shadowOpacity: 0.5, shadowRadius: 12, shadowOffset: { width: 0, height: 6 }, elevation: 8 },
  vtlSc: { paddingVertical: 10, paddingHorizontal: 12 },
  vtlX: { position: 'absolute', top: 0, right: 0, minWidth: 40, minHeight: 40, alignItems: 'center', justifyContent: 'center', backgroundColor: 'rgba(10,14,20,0.94)', borderRadius: 8 },
  vtlXt: { color: '#9fb0c2', fontSize: 20, lineHeight: 22 },
  note: { position: 'absolute', top: 56, alignSelf: 'center', backgroundColor: 'rgba(10,14,20,0.9)', paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6 },
  noteTxt: { color: '#dfe7ef', fontFamily: MONO, fontSize: 12 },
  trKey: { alignSelf: 'flex-start', marginTop: 6, backgroundColor: '#1d2a36', color: '#e3eaf1', borderWidth: 1, borderColor: '#3c5266', borderRadius: 5,
           fontFamily: MONO, fontWeight: '600', fontSize: 11, paddingVertical: 4, paddingHorizontal: 9, overflow: 'hidden' },
  trOn: { backgroundColor: '#ffd34d', color: '#111', borderColor: '#ffd34d' },
  trNote: { color: '#9fb0c2', fontFamily: MONO, fontSize: 11, marginTop: 4 },
});

