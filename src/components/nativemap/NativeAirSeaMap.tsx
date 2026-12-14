/**
 * NativeAirSeaMap.tsx — ★★★ THE AIR & SEA MAP ON MAPLIBRE NATIVE (VibeSDR-v12-native-maps-plan.md). It replaces the
 * WebView page for MapOverlay kind 'airsea' only; every other map kind stays on the WebView, and so does this one when
 * the native map cannot start (onFail — the host then loads the WebView map for the session).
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
import { Image, NativeModules, PixelRatio, Platform, StyleSheet, Text, View } from 'react-native';
import { Camera, GeoJSONSource, Images, Layer, Map as MLMap, type CameraRef, type MapRef } from '@maplibre/maplibre-react-native';
import type { TrackItem } from '../../services/tracks';
import type { AdsbMapPrefs } from '../../services/adsbTypes';
import { ensureMapglPack, mapglDir, bundlePackUris } from '../../services/mapglPack';
import { nightRing, prepareNativeStyle } from '../../mapkit/nativeMapStyle';
import {
  adsb, EMPTY_FC, ingestAircraft, aircraftFeatures, acImageSvg, acTrail, acCardHtml, acWhere, tones, itemFeatures, shapeFeatures,
  allTrailFeatures, arcFeatures, selTrailFeature, ringFeatures, rangeFeatures, parseRange, rxFeature, rxSvg, budget, fitPoints,
  fitCamera, placeAllLabels, mppOf, FOCUS_ZOOM_GL, LABEL_ZOOM_GL, ndbFeatures, airSeaLegend,
  type AcStore, type RangeData, type View as MapView, type NdbFeedBeacon,
} from '../../mapkit/airSeaFeatures';
import { frameVerdict, type TierParams } from '../../mapkit/mapTier';
import { acRaster, assetAsData, itemRaster, svgRaster } from './iconRaster';
import HtmlCard, { cardTitle, cardWords } from './HtmlCard';

const STYLE_SRC = require('../../../assets/mapgl/vibemap-style.json');
/** ★ the basemap's own SDF glyphs (the airports, heliports, ports) — the ones vibemapgl.js registers on the web map */
//   ★ drawn at 2 px a point, as the web adds them (pixelRatio 2) — a plain require would read them as 1x, twice the size
const at2x = (m: number) => ({ source: { uri: Image.resolveAssetSource(m).uri, scale: 2 }, sdf: true });
const BASE_ICONS: Record<string, { source: unknown; sdf: boolean }> = {
  'vs-airport': at2x(require('../../../assets/mapgl/icons/vs-airport.png')),
  'vs-heli': at2x(require('../../../assets/mapgl/icons/vs-heli.png')),
  'vs-port': at2x(require('../../../assets/mapgl/icons/vs-port.png')),
};

export interface NativeAirSeaHandle { call: (fn: string, ...args: unknown[]) => void }
export interface NativeCard { key: string; title: string; words: string; body: React.ReactNode }

export interface NativeAirSeaProps {
  items: TrackItem[];
  rx: { lat: number; lon: number } | null;
  profile: string;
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
}

interface Urls { basic: string; relief: string | null; runways: string | null; glyphs: string }
async function resolveUrls(): Promise<Urls> {
  if (Platform.OS === 'android') {
    const mod = NativeModules.VibePowerModule as { mapglBundleDir?: () => Promise<string> } | undefined;
    if (!mod?.mapglBundleDir) throw new Error('no map bundle');
    const abs = (await mod.mapglBundleDir()).replace(/\/+$/, '');
    return { basic: 'pmtiles://asset://mapgl/vibemap-basic.pmtiles', relief: 'pmtiles://asset://mapgl/vibemap-relief.pmtiles',
             runways: 'pmtiles://asset://mapgl/vibemap-runways.pmtiles', glyphs: 'file://' + abs + '/fonts/{fontstack}/{range}.pbf' };
  }
  await ensureMapglPack();
  const packs = bundlePackUris();
  const u = (n: string) => { const p = packs.get(n); if (!p) throw new Error('no pack ' + n); return 'pmtiles://' + (p.startsWith('file://') ? p : 'file://' + p); };
  const docs = mapglDir().uri.replace(/\/+$/, '');
  return { basic: u('vibemap-basic.pmtiles'), relief: u('vibemap-relief.pmtiles'), runways: u('vibemap-runways.pmtiles'), glyphs: docs + '/fonts/{fontstack}/{range}.pbf' };
}

const HYST = { slack: 0.3, inHyst: 0.6, inHold: 4000, centreFrac: 0.12, centreHold: 3000, minGap: 1500 };   // mapAutoFit.ts AUTOFIT_HYST
const GLIDE_MS = 2200;
const T = { ring: 'rgba(255,160,0,0.30)', ringLbl: 'rgba(255,184,51,0.6)', label: 'rgba(225,238,228,0.88)', halo: 'rgba(0,0,0,0.9)', range: 'rgb(255,56,210)' };
const FONT = ['JetBrains Mono Regular'], FONT_B = ['JetBrains Mono Bold'];

type Auto = 'on' | 'paused' | 'off';

const NativeAirSeaMap = forwardRef<NativeAirSeaHandle, NativeAirSeaProps>(function NativeAirSeaMap(p, ref) {
  const [urls, setUrls] = useState<Urls | null>(null);
  const [profile, setProfile] = useState(p.profile || 'airsea');
  useEffect(() => { setProfile(p.profile || 'airsea'); }, [p.profile]);
  const onFailRef = useRef(p.onFail); onFailRef.current = p.onFail;
  useEffect(() => { let live = true; resolveUrls().then((u) => { if (live) setUrls(u); }, (e) => onFailRef.current('pack: ' + String(e?.message ?? e))); return () => { live = false; }; }, []);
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
  const [budgetShown, setBudgetShown] = useState('');
  const fileText = useRef(new Map<string, string>());
  const trOk = useRef(new Map<string, { words: string; showing: boolean; busy: boolean; note: string }>());
  const [cardTick, setCardTick] = useState(0);
  const [selTrail, setSelTrail] = useState<[number, number][]>([]);
  const [acTr, setAcTr] = useState<Array<[number, number, number | null]> | null>(null);
  const [ndbSel, setNdbSel] = useState('');
  const [rangeData, setRangeData] = useState<RangeData | null>(null);
  const prefs = p.adsbPrefs;

  // ── the aircraft store, fed by each report (the items' _adsb) ──
  const store = useRef<AcStore>(new Map());
  useEffect(() => { ingestAircraft(store.current, p.items, Date.now(), p.tier.trailPts); }, [p.items, p.tier.trailPts]);
  const rest = useMemo(() => p.items.filter((i) => !i._adsb), [p.items]);

  // ── the range outline: /adsb/range, on open and every 15 min while shown ──
  useEffect(() => {
    if (!p.imageBase || !prefs.range) return;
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
          .map((q) => [Number(q[0]), Number(q[1]), q[2] == null ? null : Number(q[2])] as [number, number, number | null]);
        if (pts.length >= 2) setAcTr(pts);
      }).catch(() => {});
      return () => { live = false; };
    }
    p.trail(sel).then((pts) => { if (live) setSelTrail((Array.isArray(pts) ? pts : []).filter((q) => Array.isArray(q) && Number.isFinite(q[0]) && Number.isFinite(q[1])).slice(-400)); }, () => {});
    return () => { live = false; };
  }, [sel]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE FRAME: every 1/hz s — the aircraft (glided), the items, the budget, the labels ──
  const [frame, setFrame] = useState<{ ac: any; it: any; nb: { b: any; u: any } | null } | null>(null);
  const labelled = useRef<Set<string>>(new Set());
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
  const build = useCallback(() => {
    const q = pr.current, now = Date.now(), v = view.current, z = v?.zoom ?? 3;
    const acAll = [...store.current.values()];
    const b = budget(acAll, rest, q.tier.maxMarkers, { selected: selRef.current, rx: q.rx });
    if (b.words !== budgetWords.current) { budgetWords.current = b.words; q.onBudget(b.words); setBudgetShown(b.words); }
    const vb: [number, number, number, number] | null = v ? padBox(v) : null;
    const it = itemFeatures(b.items, { selected: selRef.current, zoom: z, view: vb });
    // ★ labels: decided at most twice a second (adsblayer LABEL_EVERY_MS), sticky, capped by the tier
    if (v && now - lastLabelAt.current >= 500) {
      lastLabelAt.current = now;
      {
        const cand: Array<{ key: string; lat: number; lon: number; pri: number; text: string; lines?: number }> = [];
        if (prefs.labels) for (const s of b.ac) { const w = acWhere(s, now, q.tier.animate); cand.push({ key: s.key, lat: w.lat, lon: w.lon, pri: s.key === selRef.current ? -1 : 1, text: String(s.a.flight || s.hex), lines: 2 }); }
        if (z >= LABEL_ZOOM_GL) for (const d of it.drawn) cand.push({ key: d.key, lat: d.lat, lon: d.lon, pri: d.pri, text: d.label });
        labelled.current = placeAllLabels(v, cand, labelled.current, q.tier.labels);
      }
    }
    const ac = aircraftFeatures(b.ac, now, { selected: selRef.current, animate: q.tier.animate, labelled: prefs.labels ? labelled.current : new Set() });
    for (const f of it.fc.features) { const k = (f.properties as any).k; (f.properties as any).L = labelled.current.has(k) || k === selRef.current ? 1 : 0; }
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
    let nb: { b: any; u: any } | null = null;
    if (q.ndb) {
      const n = ndbFeatures(q.ndb.beacons, q.ndb.unheard, q.ndb.showUnheard);
      for (const [id, svg] of n.images) added = addImage(id, () => svgRaster(id, svg, 34, 18, scale)) || added;
      nb = { b: n.b, u: n.u };
    }
    if (added) setImagesV((x) => x + 1);
    setFrame({ ac: ac.fc, it: it.fc, nb });
    // ★ the selected aircraft's card follows its live values
    if (selRef.current && selRef.current.startsWith('adsb:')) setCardTick((x) => x + 1);
  }, [rest, prefs.labels, scale]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { build(); }, [build, p.items, sel, p.ndb]);
  useEffect(() => {
    const t = setInterval(build, Math.round(1000 / Math.max(1, p.tier.hz)));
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
  const shapes = useMemo(() => shapeFeatures(rest, sel, view.current?.zoom ?? 3), [rest, sel, viewTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const trails = useMemo(() => allTrailFeatures(rest, sel, p.tier.trailPts), [rest, sel, p.tier.trailPts]);
  const arcs = useMemo(() => arcFeatures(rest, p.rx), [rest, p.rx]);
  const rings = useMemo(() => (prefs.rings ? ringFeatures(p.rx, view.current) : { lines: EMPTY_FC, labels: EMPTY_FC }), [prefs.rings, p.rx, viewTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const range = useMemo(() => (prefs.range ? rangeFeatures(p.rx, rangeData, prefs.rangeAll) : EMPTY_FC), [prefs.range, prefs.rangeAll, p.rx, rangeData]);
  const [night, setNight] = useState(() => ({ type: 'Feature', properties: {}, geometry: { type: 'Polygon', coordinates: [nightRing(new Date())] } }) as GeoJSON.Feature);
  useEffect(() => { const t = setInterval(() => setNight({ type: 'Feature', properties: {}, geometry: { type: 'Polygon', coordinates: [nightRing(new Date())] } }), 60_000); return () => clearInterval(t); }, []);
  const acTrailFc = useMemo(() => {
    if (!acTr || !sel) return null;
    const s = [...store.current.values()].find((x) => x.key === sel);
    return acTrail(acTr, s ? acWhere(s, Date.now(), false) : null);
  }, [acTr, sel, frame]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE CARD (MapChrome's item card): an aircraft's from the layer's rows, an item's own _cd ──
  useEffect(() => {
    if (!sel) { p.onCard(null); return; }
    const s = [...store.current.values()].find((x) => x.key === sel);
    let html = '', fFile = '';
    if (s) html = acCardHtml(s.a, p.rx, acWhere(s, Date.now(), pr.current.tier.animate));
    else { const it = rest.find((i) => i.key === sel); if (!it) { p.onCard(null); return; } html = it._cd || ''; fFile = it._f || ''; }
    const tr = fFile ? trOk.current.get(fFile) : undefined;
    const body = (
      <View>
        <HtmlCard html={html} hideTitle fileText={(f) => fileText.current.get(f) ?? null} />
        {tr && <Text accessibilityRole="button" onPress={() => p.onMessage({ t: 'trkTr', f: fFile })}
          style={[st.trKey, tr.showing && st.trOn]}>{tr.busy ? 'TRANSLATING…' : tr.showing ? 'ORIGINAL' : 'TRANSLATE'}</Text>}
        {tr?.note ? <Text style={st.trNote}>{tr.note}</Text> : null}
      </View>
    );
    p.onCard({ key: sel, title: cardTitle(html), words: cardWords(html), body });
  }, [sel, cardTick, rest]);   // eslint-disable-line react-hooks/exhaustive-deps
  const choose = (k: string | null, tell = true) => {
    setSel(k);
    if (tell) pr.current.onMessage({ t: 'trkSel', key: k });
    if (k) { const it = rest.find((i) => i.key === k); if (it?._f) pr.current.onMessage({ t: 'trkCard', f: it._f, title: (it._lb || '').slice(0, 80) }); }
  };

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
    const fg = new Map(q.items.filter((i) => i._adsb).map((i) => [i.key, (i as { _fg?: string })._fg ?? 'adsb']));
    const ac = [...store.current.values()].map((s) => ({ key: s.key, lat: s.fix.lat, lon: s.fix.lon, _fg: fg.get(s.key) ?? 'adsb' } as any));
    const g = group.current;
    const pts = fitPoints([...ac, ...rest] as TrackItem[], g === 'all' ? '' : g, q.rx);
    if (!pts.length) return null;
    const ins = inset();
    const cam = fitCamera(pts, q.rx, v.w, v.h, ins);
    if (!cam) return null;
    // ★ the view's centre sits off the box's by half the inset
    const M = adsb().maths, ws = 512 * Math.pow(2, cam.zoom), c = M.merc(cam.center.lat, cam.center.lon);
    const cc = M.unmerc(c.x - (ins.l - ins.r) / 2 / ws, c.y - (ins.t - ins.b) / 2 / ws);
    return { center: { lat: cc.lat, lon: cc.lon }, zoom: cam.zoom, pts };
  };
  const glide = (center: { lat: number; lon: number }, zoom: number, jump = false) => {
    busyUntil.current = Date.now() + (jump ? 100 : GLIDE_MS + 100);
    const c = camRef.current;
    if (!c) return;
    if (jump) c.jumpTo({ center: [center.lon, center.lat], zoom });
    else c.easeTo({ center: [center.lon, center.lat], zoom, duration: pr.current.tier.animate ? GLIDE_MS : 0, easing: 'ease' });
  };
  const fitNow = () => { const t = target(); if (t) { glide(t.center, t.zoom - HYST.slack, firstFit.current); firstFit.current = false; az.current?.reset(); } };
  useEffect(() => {
    const t = setInterval(() => {
      const v = view.current;
      if (!v || auto.current !== 'on') return;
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
  }, [rest]);   // eslint-disable-line react-hooks/exhaustive-deps
  const pause = () => { if (auto.current === 'on') { auto.current = 'paused'; tell(true); } };

  // ── what the MAP CARDS read back (the page's cardsTell) ──
  const sig = useRef('');
  const tell = (force = false) => {
    const v = view.current;
    const o = { t: 'cardsState', auto: auto.current, aircraft: false, rings: !!prefs.rings, range: !!prefs.range, rangeOffered: !!rangeData,
                labels: prefs.labels !== false, mpp: v ? Math.round(mppOf(v) * 100) / 100 : 0 };
    const s = JSON.stringify(o);
    if (!force && s === sig.current) return;
    sig.current = s; pr.current.onMessage(o);
  };
  useEffect(() => { tell(true); }, [prefs.rings, prefs.range, prefs.labels, rangeData]);   // eslint-disable-line react-hooks/exhaustive-deps
  const legendOn = useRef(false);
  const sendLegend = () => pr.current.onMessage({ t: 'legend', items: airSeaLegend(!!prefs.rangeAll, !!prefs.range && !!rangeData) });
  useEffect(() => { if (legendOn.current) sendLegend(); }, [prefs.rangeAll, prefs.range, rangeData]);   // eslint-disable-line react-hooks/exhaustive-deps
  const setPrefs = (patch: Partial<AdsbMapPrefs>) => pr.current.onMessage({ t: 'adsbPrefs', prefs: { ...pr.current.adsbPrefs, ...patch } });

  // ── THE BRIDGE: the page's function names ──
  useImperativeHandle(ref, () => ({
    call: (fn: string, ...a: unknown[]) => {
      const v = view.current;
      switch (fn) {
        case '__cardsCtl': {
          const k = String(a[0]);
          if (k === 'auto') { auto.current = auto.current === 'on' ? 'off' : 'on'; if (auto.current === 'on') { az.current?.reset(); fitNow(); } }
          else if (k === 'fit') { auto.current = 'on'; fitNow(); }
          else if (k === 'centre') { const rx = pr.current.rx; if (rx && v) { pause(); glide(rx, v.zoom); } }
          else if (k === 'rings') setPrefs({ rings: !prefs.rings });
          else if (k === 'range') setPrefs({ range: !prefs.range });
          else if (k === 'labels') setPrefs({ labels: !prefs.labels });
          tell(true); return;
        }
        case '__cardsZoom': if (v) { pause(); camRef.current?.zoomTo(Math.max(0, Math.min(14, v.zoom + (Number(a[0]) > 0 ? 1 : -1))), { duration: 300 }); } return;
        case '__trkFocus': case '__ndbFocus': {
          const k = String(a[0] ?? '');
          if (fn === '__ndbFocus') { const b = pr.current.ndb?.beacons.find((x) => x.key === k); if (b) { setNdbSel(k); pause(); glide(b, Math.max(v?.zoom ?? 0, FOCUS_ZOOM_GL)); } return; }
          const s = [...store.current.values()].find((x) => x.key === k);
          const at = s ? acWhere(s, Date.now(), pr.current.tier.animate) : rest.find((i) => i.key === k);
          choose(k, false);
          if (at) { pause(); glide({ lat: at.lat, lon: at.lon }, Math.max(v?.zoom ?? 0, FOCUS_ZOOM_GL)); }
          return;
        }
        case '__ndbSelect': setNdbSel(String(a[0] ?? '')); return;
        case '__trkSelect': choose(typeof a[0] === 'string' && a[0] ? a[0] : null); return;
        case '__trkListW': { const w = Number(a[0]) || 0, h = Number(a[1]) || 0; obst.current = w > 0 && h > 0 ? { w: w + 20, h: h + 20 } : null; return; }
        case '__cardsFitTo': group.current = String(a[0] ?? ''); az.current?.reset(); if (auto.current === 'on') fitNow(); return;
        case '__trkFit': auto.current = 'on'; fitNow(); tell(true); return;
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
        default: return;   // __cardsArea / __cardsBr / __trkCamera / __trkRoute: the native frame needs none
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
    if (s.userInteraction) { userAt.current = Date.now(); pause(); }
    view.current = { lat: s.center[1], lon: s.center[0], zoom: s.zoom, w: size.current.w, h: size.current.h };
    if (done) {
      setViewTick((x) => x + 1); tell();
      const vb = padBox(view.current);
      pr.current.onMessage({ t: 'trkView', b: vb.map((x) => Math.round(x / 2) * 2) });
    }
  };

  if (!style) return <View style={StyleSheet.absoluteFill} />;
  const nightFc = { type: 'FeatureCollection', features: [night] } as GeoJSON.FeatureCollection;
  return (
    <View style={StyleSheet.absoluteFill} onLayout={(e) => { size.current = { w: e.nativeEvent.layout.width, h: e.nativeEvent.layout.height }; if (view.current) { view.current.w = size.current.w; view.current.h = size.current.h; } }}>
      <MLMap ref={mapRef} style={StyleSheet.absoluteFill} mapStyle={style} attribution={false} logo={false} compass={false}
        touchRotate={false} touchPitch={false}
        onDidFailLoadingMap={() => p.onFail('map failed to load')}
        onDidFinishLoadingMap={() => { startCheck(); setTimeout(() => pr.current.onReady?.(), 0); mapRef.current?.getViewState().then((vs) => onRegion({ center: vs.center, zoom: vs.zoom }, true), () => {}); }}
        onRegionIsChanging={(e) => onRegion(e, false)}
        onRegionDidChange={(e) => onRegion(e, true)}
        onPress={() => { if (selRef.current) choose(null); setNdbSel(''); pr.current.onMessage({ t: 'mapTap' }); }}>
        <Camera ref={camRef} initialViewState={p.rx ? { center: [p.rx.lon, p.rx.lat], zoom: 5 } : { center: [0, 45], zoom: 2 }} minZoom={1} maxZoom={14} />
        <Images images={images.current as any} />
        <GeoJSONSource id="vs-night" data={nightFc}>
          <Layer id="vs-night" type="fill" beforeId={firstSymbol} paint={{ 'fill-color': '#000', 'fill-opacity': 0.28, 'fill-antialias': false }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-shape-f" data={shapes.fills}>
          <Layer id="nm-shape-fill" type="fill" paint={{ 'fill-color': ['get', 'c'], 'fill-opacity': ['get', 'fo'] }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-shape-l" data={shapes.lines}>
          <Layer id="nm-shape-line" type="line" filter={['==', ['get', 'd'], 0]} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'] }} />
          <Layer id="nm-shape-dash" type="line" filter={['==', ['get', 'd'], 1]} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'], 'line-dasharray': [4, 4] }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-shape-p" data={shapes.points}>
          <Layer id="nm-shape-pt" type="circle" paint={{ 'circle-radius': 3, 'circle-color': ['get', 'c'], 'circle-opacity': ['get', 'o'] }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-range" data={range}>
          <Layer id="nm-range-fill" type="fill" filter={['==', ['get', 'k'], 'w']} paint={{ 'fill-color': T.range, 'fill-opacity': 0.09 }} />
          <Layer id="nm-range-all" type="line" filter={['==', ['get', 'k'], 'a']} layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-color': T.range, 'line-width': 1.5, 'line-opacity': 0.85, 'line-dasharray': [0.1, 3] }} />
          <Layer id="nm-range-line" type="line" filter={['==', ['get', 'k'], 'w']} layout={{ 'line-join': 'round' }} paint={{ 'line-color': T.range, 'line-width': 3, 'line-opacity': 0.95 }} />
          <Layer id="nm-range-lbl" type="symbol" filter={['==', ['get', 'k'], 'l']}
            layout={{ 'symbol-placement': 'line', 'symbol-spacing': 280, 'text-field': ['get', 't'], 'text-font': FONT, 'text-size': 11, 'text-letter-spacing': 0.08,
                      'text-keep-upright': true, 'text-offset': [0, -0.9], 'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': T.range, 'text-halo-color': T.halo, 'text-halo-width': 1.4 }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-rings" data={rings.lines}>
          <Layer id="nm-rings" type="line" paint={{ 'line-color': T.ring, 'line-width': 1, 'line-dasharray': [4, 6] }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-ringlbl" data={rings.labels}>
          <Layer id="nm-ringlbl" type="symbol"
            layout={{ 'text-field': ['get', 't'], 'text-font': FONT, 'text-size': 10, 'text-anchor': ['get', 'a'] as any,
                      'text-offset': ['match', ['get', 'a'], 'bottom', ['literal', [0, -0.3]], 'top', ['literal', [0, 0.3]], 'left', ['literal', [0.4, 0]], ['literal', [-0.4, 0]]] as any,
                      'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': T.ringLbl, 'text-halo-color': T.halo, 'text-halo-width': 1.2 }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-arcs" data={arcs}>
          <Layer id="nm-arcs" type="line" paint={{ 'line-color': '#9fd8ff', 'line-width': 1.2, 'line-opacity': 0.35 }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-alltrails" data={trails}>
          <Layer id="nm-alltrails-case" type="line" layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-color': '#000', 'line-opacity': 0.55, 'line-width': ['case', ['==', ['get', 's'], 1], 6.5, 4] }} />
          <Layer id="nm-alltrails" type="line" layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-color': ['get', 'c'], 'line-width': ['case', ['==', ['get', 's'], 1], 4.5, 2] }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-seltrail" data={selTrailFeature(selTrail)}>
          <Layer id="nm-seltrail" type="line" paint={{ 'line-color': '#ffd34d', 'line-width': 2.5, 'line-opacity': 0.85, 'line-dasharray': [3, 2] }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-actrail" data={acTrailFc?.fc ?? EMPTY_FC} lineMetrics>
          <Layer id="nm-actrail-glow" type="line" layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-width': 9, 'line-blur': 6, 'line-opacity': 0.35, 'line-gradient': (acTrailFc?.gradient ?? ['interpolate', ['linear'], ['line-progress'], 0, 'rgba(0,0,0,0)', 1, 'rgba(0,0,0,0)']) as any }} />
          <Layer id="nm-actrail" type="line" layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-width': 3, 'line-gradient': (acTrailFc?.gradient ?? ['interpolate', ['linear'], ['line-progress'], 0, 'rgba(0,0,0,0)', 1, 'rgba(0,0,0,0)']) as any }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-rx" data={rxFeature(p.rx)}>
          <Layer id="nm-rx" type="symbol" layout={{ 'icon-image': 'rx', 'icon-anchor': 'bottom', 'icon-allow-overlap': true, 'icon-ignore-placement': true }} />
        </GeoJSONSource>
        {frame?.nb && (
          <>
            <GeoJSONSource id="nm-ndb-u" data={frame.nb.u}>
              <Layer id="nm-ndb-u" type="circle" paint={{ 'circle-radius': 2.5, 'circle-color': 'rgba(170,170,170,0.55)' }} />
              <Layer id="nm-ndb-ulbl" type="symbol" minzoom={7} layout={{ 'text-field': ['get', 'i'], 'text-font': FONT, 'text-size': 9, 'text-offset': [0, 0.9], 'text-anchor': 'top' }}
                paint={{ 'text-color': 'rgba(190,190,190,0.7)', 'text-halo-color': T.halo, 'text-halo-width': 1 }} />
            </GeoJSONSource>
            <GeoJSONSource id="nm-ndb" data={frame.nb.b} onPress={(e) => { e.stopPropagation(); const k = String((e.nativeEvent.features?.[0]?.properties as any)?.k ?? ''); setNdbSel(k); p.onMessage({ t: 'ndbSel', key: k }); }}>
              <Layer id="nm-ndb-sel" type="circle" filter={['==', ['get', 'k'], ndbSel]} paint={{ 'circle-radius': 13, 'circle-color': 'rgba(255,229,102,0.10)', 'circle-stroke-color': 'rgba(255,229,102,0.85)', 'circle-stroke-width': 1.5, 'circle-translate': [8, 0] }} />
              <Layer id="nm-ndb-icons" type="symbol" layout={{ 'icon-image': ['get', 'img'], 'icon-anchor': 'left', 'icon-offset': [-9, 0], 'icon-allow-overlap': true, 'icon-ignore-placement': true, 'symbol-sort-key': ['get', 'z'] }} />
              <Layer id="nm-ndb-lbl" type="symbol" layout={{ 'text-field': ['get', 'l'], 'text-font': FONT, 'text-size': 11, 'text-anchor': 'top', 'text-offset': [0.6, 0.9], 'text-allow-overlap': false, 'symbol-sort-key': ['get', 'z'] }}
                paint={{ 'text-color': ['case', ['get', 'st'], 'rgba(255,214,120,0.55)', '#ffd27a'], 'text-halo-color': T.halo, 'text-halo-width': 1.2 }} />
            </GeoJSONSource>
          </>
        )}
        <GeoJSONSource id="nm-items" data={frame?.it ?? EMPTY_FC} onPress={(e) => { e.stopPropagation(); const k = (e.nativeEvent.features?.[0]?.properties as any)?.k; if (typeof k === 'string') choose(k); }}>
          <Layer id="nm-items" type="symbol" filter={['has', 'img']}
            layout={{ 'icon-image': ['get', 'img'], 'icon-rotate': ['get', 'rot'], 'icon-rotation-alignment': 'map', 'icon-allow-overlap': true, 'icon-ignore-placement': true, 'symbol-sort-key': ['get', 'rk'] }}
            paint={{ 'icon-opacity': ['get', 'op'] }} />
          <Layer id="nm-items-lbl" type="symbol" filter={['all', ['has', 'lb'], ['==', ['get', 'L'], 1]]}
            layout={{ 'text-field': ['get', 'lb'], 'text-font': FONT_B, 'text-size': 10.5, 'text-anchor': 'left', 'text-offset': [1.1, 0], 'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': '#e8eef5', 'text-halo-color': '#000', 'text-halo-width': 1.4 }} />
        </GeoJSONSource>
        <GeoJSONSource id="nm-ac" data={frame?.ac ?? EMPTY_FC} onPress={(e) => { e.stopPropagation(); const k = (e.nativeEvent.features?.[0]?.properties as any)?.k; if (typeof k === 'string') choose(k); }}>
          <Layer id="nm-ac" type="symbol"
            layout={{ 'icon-image': ['get', 'img'], 'icon-rotate': ['get', 'rot'], 'icon-rotation-alignment': 'map', 'icon-allow-overlap': true, 'icon-ignore-placement': true, 'symbol-sort-key': ['get', 'z'] }} />
          <Layer id="nm-ac-lbl" type="symbol" filter={['has', 'lbl']}
            layout={{ 'text-field': ['format', ['get', 'lbl'], {}, ['coalesce', ['get', 'al'], ''], { 'text-color': ['coalesce', ['get', 'alc'], T.label] }] as any,
                      'text-font': FONT, 'text-size': 10, 'text-line-height': 1.15, 'text-anchor': 'left', 'text-justify': 'left', 'text-offset': [1.25, 0],
                      'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': T.label, 'text-halo-color': T.halo, 'text-halo-width': 1.2 }} />
        </GeoJSONSource>
      </MLMap>
      {!!note && <View pointerEvents="none" style={st.note}><Text style={st.noteTxt}>{note}</Text></View>}
      {/* ★★ the tier's ceiling, said on the map — never a silent cut (the lists keep every row) */}
      {!!budgetShown && <View pointerEvents="none" style={[st.note, { top: note ? 92 : 56 }]}><Text style={st.noteTxt}>{budgetShown}</Text></View>}
    </View>
  );
});
export default NativeAirSeaMap;

/** The view's box [s, w, n, e], padded by half a screen each way (the page's trkView, the _vb test). */
function padBox(v: MapView): [number, number, number, number] {
  const M = adsb().maths, ws = 512 * Math.pow(2, v.zoom), c = M.merc(v.lat, v.lon);
  const a = M.unmerc(c.x - v.w / ws, c.y - v.h / ws), b = M.unmerc(c.x + v.w / ws, c.y + v.h / ws);
  return [Math.max(-85, b.lat), Math.max(-180, a.lon), Math.min(85, a.lat), Math.min(180, b.lon)];
}

const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });
const st = StyleSheet.create({
  note: { position: 'absolute', top: 56, alignSelf: 'center', backgroundColor: 'rgba(10,14,20,0.9)', paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6 },
  noteTxt: { color: '#dfe7ef', fontFamily: MONO, fontSize: 12 },
  trKey: { alignSelf: 'flex-start', marginTop: 6, backgroundColor: '#1d2a36', color: '#e3eaf1', borderWidth: 1, borderColor: '#3c5266', borderRadius: 5,
           fontFamily: MONO, fontWeight: '600', fontSize: 11, paddingVertical: 4, paddingHorizontal: 9, overflow: 'hidden' },
  trOn: { backgroundColor: '#ffd34d', color: '#111', borderColor: '#ffd34d' },
  trNote: { color: '#9fb0c2', fontFamily: MONO, fontSize: 11, marginTop: 4 },
});
