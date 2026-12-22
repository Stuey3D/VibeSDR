/**
 * mapSnap.ts — ★★★ 12-15 SNAP ON A VIBESERVER's OWN MAPS (Stuart, after the native UberSDR HFDL map in build 680: "we need to
 * make our HFDL map do this animation, it is proper ASMR and feels like a waste to have cool animations for just UberSDR";
 * then: "probably best not add it to ADSB as the map would be going haywire, but for slower modes like HFDL alongside DSC
 * would be good"; "on HFDL same as UberSDR so plane and groundstation in the same view").
 *
 * The UberSDR HFDL map's SNAP (NativeHfdlMap.tsx / MapOverlay's `KIND==='hfdl'` page), for the AIR & SEA map (app native +
 * web TrackView) and the app's own DSC map (NativeTrackMap kind 'dsc'): each time a NEWER position is decoded the camera
 * glides to it (MapLibre's own animation, 0.9 s), the latest pill at the foot says what it was, it and its station glow, and
 * rings pulse on arrival. Then it waits for the next.
 *
 *   · WHAT FLIES IT: an HFDL position (an aircraft whose position came from HFDL — `posSrc` 'HFDL') and a DSC call with a
 *     position. NEVER ADS-B (a fix a second — "the map would be going haywire"), and not VDL2 / ACARS / ADS-C (left out with
 *     ADS-B: the busy VHF datalink would fly the map every few seconds near an airport). The builders mark them (`_snap`):
 *     aviationMap.ts avPlaneItems, shippingMap.ts dscPinItems, dsc.ts dscItems.
 *   · HFDL frames the aircraft AND the ground station it was heard via (hfdlSnapBox, 30 % / 4° padding, no closer than
 *     HFDL_SNAP_MAX_GL); a DSC ship ALONE, zoomed in at HFDL_FLY_GL (Stuart 12-15: "zoom in alone"), as an aircraft with no
 *     station known — the UberSDR map's numbers.
 *   · AUTO IS SNAP (Stuart 12-15: "snap by default controlled in the map controls chip — the auto zoom is the snap, fit is the
 *     fit all on screen"), as on the UberSDR HFDL map: on a map with HFDL / DSC to follow, the MAP card's AUTO key follows the
 *     latest (on) or leaves the camera where it is (off), and the auto fit never moves the camera; FIT frames everything
 *     once. A map with none (ADS-B only) keeps its auto fit exactly as it was ("ADSB keeps the FIT to furthest plane").
 *   · A PERSON's HAND WINS: a touch, drag, pinch or wheel holds SNAP for SNAP_HOLD_MS (the pill and the glow still follow;
 *     the camera does not); after that the next decode flies again — as the UberSDR map, which simply flies on the next.
 *   · OPENING THE MAP flies nothing: the first SNAP_PRIME_MS of data is history (the pill shows its newest); the open view
 *     stays the auto fit's.
 *
 * ★ Pure (no React Native, no DOM): the app and the web client import it; scripts/test_map_snap.ts tests it in node.
 */
import { hfdlSnapBox, HFDL_SNAP_MAX_GL, HFDL_FLY_GL } from './hfdlFeatures';

/** What a builder marks on an item SNAP may fly to (TrackItem._snap). */
export interface SnapInfo {
  kind: 'hfdl' | 'dsc';
  /** when the position was decoded (ms, epoch) */
  t: number;
  /** the pill's first word: the callsign / registration, or the MMSI */
  cs: string;
  /** the ground station's name (HFDL) — the pill's "via …" */
  via?: string;
  /** the ground station's place (HFDL), when known — framed with the aircraft */
  gs?: { lat: number; lon: number } | null;
  /** the glow's / rings' colour ("r,g,b") */
  rgb?: string;
}
export interface SnapCand extends SnapInfo { key: string; lat: number; lon: number }

export const SNAP_STORE = 'vibesdr.airSeaSnap';          // ★ AUTO's state where it follows (AsyncStorage / localStorage), '1' | '0'
/** what AUTO follows on these maps — the key's words (MapChrome autoWords, the web's AUTO key) */
export const SNAP_WHAT = 'HFDL or DSC position';
/** AUTO's label where it follows — the same words as the UberSDR HFDL map's AUTO (MapChrome AUTO_FOLLOW_LABEL) */
export const AUTO_FOLLOW_LABEL = 'AUTO \u00b7 follow latest';
/* ★★★ 12-21 the TWO keys described (AGENTS.md: the copy follows the control) */
export const SNAP_HELP = 'Two AUTO keys (MAP) where there are HFDL or DSC positions, one at a time: AUTO \u00b7 latest HFDL flies the camera to each new position as it is heard \u2014 an HFDL aircraft with the ground station it was heard via, a DSC ship on its own \u2014 and after a few seconds goes back to the view it left; AUTO \u00b7 fit to (FIT TO\u2019s layer, e.g. ADS-B) instead glides gently to keep that layer in view, as the ADS-B map does, and new positions only glow. Pressing one turns the other off; pressing the lit one leaves the camera where it is. FIT frames once. Move the map and it holds for a few seconds.';
/** ★★ 12-16 Stuart: "the focus on the aircraft and groundstation can time out after a few seconds and return to the full
 *  zoomed out level rather than waiting for another signal to trigger a move" — the time on the latest before going home */
export const SNAP_FOCUS_MS = 6000;
export const SNAP_HOLD_MS = 8000;      // a person's move holds the camera this long after their last touch
export const SNAP_PRIME_MS = 3000;     // the first data after opening: history, never flown to
export const SNAP_FRESH_MS = 10 * 60_000;   // a position older than this is never "new" (a layer switched on, a late table)
export const SNAP_BOX_MS = 900, SNAP_PT_MS = 800;   // the UberSDR map's glides (with a station / without)
export const SNAP_RING_MS = 1400, SNAP_RING_REPEATS = 3;   // adsblayer RING_MS × RING_REPEATS — the same rings
export const SNAP_HFDL_RGB = '255,166,87';                 // HFDL's colour (aviationMap AV_SRC)
export const HFDL_PAD_PT = 60;

/** Default: SNAP on (the UberSDR map's default), unless this device has said otherwise. */
export function snapStored(v: string | null | undefined): boolean { return v == null ? true : v === '1'; }

/* ★★★ 12-21 TWO AUTO KEYS, ONE AT A TIME (Stuart, the Lenovo's Air & Sea map with its PiAware ADS-B feed AND an UberSDR HFDL
 *  feed: "There should be 2 auto buttons … Auto – Fit to ADSB, Auto – Latest HFDL … only one at a time or 2 animations will
 *  fight each other for control of the map"). Where there is HFDL / DSC to follow, the camera has ONE owner, chosen here:
 *    'snap' — AUTO · latest HFDL: each new position is flown to (as since 12-15); the auto fit is held.
 *    'fit'  — AUTO · fit to <FIT TO's layer>: the ADS-B map's gentle glide keeps that layer in view; positions still glow,
 *             ring and fill the pill, but the camera never flies to them.
 *    'off'  — neither: the camera stays where it is put.
 *  Pressing the lit key turns it off; pressing the other moves the camera to it. Stored as SNAP_STORE: '1' snap, '0' off,
 *  'fit' fit (an older build reads 'fit' as off — never a flight nobody asked for). */
export type AutoChoice = 'snap' | 'fit' | 'off';
export function autoChoiceStored(v: string | null | undefined): AutoChoice { return v === 'fit' ? 'fit' : snapStored(v) ? 'snap' : 'off'; }
export function autoChoiceStore(c: AutoChoice): string { return c === 'snap' ? '1' : c === 'fit' ? 'fit' : '0'; }
/** A key pressed: the lit one → off; the other → it. */
export function autoChoicePress(now: AutoChoice, pressed: 'snap' | 'fit'): AutoChoice { return now === pressed ? 'off' : pressed; }
/** The follow key's label: what there is to follow on this map now ('AUTO · latest HFDL' — Stuart's words). */
export function autoLatestLabel(kinds: { hfdl: boolean; dsc: boolean }): string {
  return 'AUTO \u00b7 latest ' + (kinds.hfdl && kinds.dsc ? 'HFDL / DSC' : kinds.dsc ? 'DSC' : 'HFDL');
}
/** The fit key's label beside it: FIT TO's layer by name ('AUTO · fit to ADS-B'); bare where there is no FIT TO. */
export function autoFitLabel(what: string | null | undefined): string { return what ? 'AUTO \u00b7 fit to ' + what : 'AUTO \u00b7 fit'; }

/** The candidates among a map's items (those a builder marked), with a usable place. */
export function snapCands(items: readonly unknown[]): SnapCand[] {
  const out: SnapCand[] = [];
  for (const raw of items) {
    const it = raw as { key?: unknown; lat?: unknown; lon?: unknown; _snap?: SnapInfo } | null;
    const s = it?._snap;
    if (!s || (s.kind !== 'hfdl' && s.kind !== 'dsc') || typeof it!.key !== 'string') continue;
    const lat = Number(it!.lat), lon = Number(it!.lon), t = Number(s.t);
    if (!Number.isFinite(lat) || !Number.isFinite(lon) || Math.abs(lat) > 90 || Math.abs(lon) > 180 || !Number.isFinite(t)) continue;
    out.push({ ...s, key: it!.key as string, lat, lon, t });
  }
  return out;
}

const sigOf = (c: SnapCand) => `${c.lat.toFixed(5)},${c.lon.toFixed(5)}`;

/** ★★ 12-16 SNAP's way HOME (SNAP_FOCUS_MS): the view a flight left is kept — the FIRST flight's, so a run of positions
 *  still goes back to the overview, not to the last aircraft — and SNAP_FOCUS_MS after a flight lands the camera returns
 *  to it. A new position restarts the wait; a person's hand on the map (touch) forgets it: the view is theirs now. */
export class SnapHome<V> {
  home: V | null = null;
  private at = 0;
  /** a SNAP flight leaves `from` (kept only if none is kept) */
  leave(from: V | null) { if (this.home == null && from != null) this.home = from; this.at = 0; }
  /** the flight landed: home is due SNAP_FOCUS_MS from now */
  landed(now: number) { if (this.home != null) this.at = now + SNAP_FOCUS_MS; }
  /** a person moved the map: no going home */
  touch() { this.home = null; this.at = 0; }
  /** ms until home is due (null = nothing to go back to) */
  dueIn(now: number): number | null { return this.home != null && this.at ? Math.max(0, this.at - now) : null; }
  /** going home now: the view, forgotten */
  take(): V | null { const h = this.home; this.home = null; this.at = 0; return h; }
}

/** What one batch of data meant for SNAP. */
export interface SnapStep {
  /** the latest position now (the pill) — null = none yet */
  latest: SnapCand | null;
  /** a NEW latest position decoded since the last batch (null = none) — rings, and a flight if allowed */
  arrived: SnapCand | null;
  /** SNAP may fly to it now (not opening, not held by a person's hand) — the caller adds "SNAP is on" */
  fly: boolean;
  /** this map has anything SNAP could follow (no candidates = no SNAP key) */
  any: boolean;
}

/** ★ The decision: which decode is new, which is the latest, and whether the camera may go to it. */
export class SnapTracker {
  private seen = new Map<string, string>();
  private openedAt = 0;
  private heldUntil = 0;
  latest: SnapCand | null = null;

  /** a person touched / moved the map */
  touch(now: number) { this.heldUntil = Math.max(this.heldUntil, now + SNAP_HOLD_MS); }
  held(now: number): boolean { return now < this.heldUntil; }

  update(cands: readonly SnapCand[], now: number): SnapStep {
    if (!this.openedAt) this.openedAt = now;
    const priming = now - this.openedAt < SNAP_PRIME_MS;
    let arrived: SnapCand | null = null;
    for (const c of cands) {
      const sig = sigOf(c), was = this.seen.get(c.key);
      this.seen.set(c.key, sig);   // ★ kept when it leaves the map: a layer switched off and on again is not news
      if (priming || was === sig) continue;
      // ★ new: a key not seen, or a place that changed — and NEWER than the latest, and fresh
      if (now - c.t > SNAP_FRESH_MS) continue;
      if (this.latest && c.t <= this.latest.t && c.key !== this.latest.key) continue;
      if (!arrived || c.t > arrived.t) arrived = c;
    }
    if (priming) {
      // ★ the pill shows the newest heard so far; nothing flies
      let n: SnapCand | null = null;
      for (const c of cands) if (!n || c.t > n.t) n = c;
      if (n && (!this.latest || n.t >= this.latest.t)) this.latest = n;
      return { latest: this.latest, arrived: null, fly: false, any: cands.length > 0 };
    }
    if (arrived) this.latest = arrived;
    else if (this.latest) {
      // ★ the latest's own later facts (its station named after the flight) — or it is gone from the map
      const cur = cands.find((c) => c.key === this.latest!.key);
      if (cur) this.latest = { ...cur, t: Math.max(cur.t, this.latest.t) };
    }
    return { latest: this.latest, arrived, fly: !!arrived && !this.held(now), any: cands.length > 0 };
  }
}

/** ★ The pill's words: "ETH758 via Riverhead, New York, USA · 7s ago" / "MMSI 235012345 · 2m ago". A narrow map shortens the
 *  station to its first part (the UberSDR page's fitToastStation). */
export function snapAge(t: number, now: number): string {
  const s = Math.floor((now - t) / 1000);
  if (s < 5) return 'just now'; if (s < 60) return s + 's ago';
  const m = Math.floor(s / 60); return m < 60 ? m + 'm ago' : Math.floor(m / 60) + 'h ago';
}
export function snapVia(via: string | undefined, w: number): string {
  if (!via) return '';
  if (w >= 560 || via.length <= 18) return via;
  return via.split(',')[0].trim() || via;
}
export function snapPillWords(c: SnapCand, now: number, w = 1000): string {
  const v = snapVia(c.via, w);
  return [c.cs + (v ? ' via ' + v : ''), snapAge(c.t, now)].join(' · ');
}

/** ★ What the camera frames for a SNAP: HFDL — the aircraft and its ground station; DSC (or HFDL with no station known) — the
 *  point alone. `pts` null = fly to `at` at `zoom` (MapLibre zoom). `ms` = the UberSDR map's glide for it. */
export function snapFrame(c: SnapCand):
    { pts: Array<{ lat: number; lon: number }> | null; at: { lat: number; lon: number }; zoom: number; maxZoom: number; ms: number } {
  const at = { lat: c.lat, lon: c.lon };
  const other = c.kind === 'hfdl' ? (c.gs ?? null) : null;   // ★ a DSC ship alone (Stuart 12-15)
  if (other && Number.isFinite(other.lat) && Number.isFinite(other.lon)) return { pts: hfdlSnapBox(at, other), at, zoom: HFDL_SNAP_MAX_GL, maxZoom: HFDL_SNAP_MAX_GL, ms: SNAP_BOX_MS };
  return { pts: null, at, zoom: HFDL_FLY_GL, maxZoom: HFDL_FLY_GL, ms: SNAP_PT_MS };
}

/** The station's name from an HFDL aircraft's `via` ("HFDL 8977 Reykjavik, Iceland" → "Reykjavik, Iceland"). */
export function hfdlViaStation(via: string | undefined | null): string {
  const m = /^HFDL\s+[\d.]+\s*(.*)$/.exec(String(via ?? '').trim());
  return m ? m[1].replace(/^\((.*)\)$/, '$1').trim() : '';
}
/** The station named, among the stations heard (exact, else one name the start of the other). */
export function hfdlStationAt(name: string, stations: ReadonlyArray<{ name: string; lat: number; lon: number }>): { lat: number; lon: number } | null {
  if (!name) return null;
  const n = name.toLowerCase();
  const s = stations.find((x) => x.name.toLowerCase() === n) ?? stations.find((x) => { const y = x.name.toLowerCase(); return !!y && (y.startsWith(n) || n.startsWith(y)); });
  return s && Number.isFinite(s.lat) && Number.isFinite(s.lon) ? { lat: s.lat, lon: s.lon } : null;
}

/** ★ The pill's place at the foot (the UberSDR map's rule, 12-15): above a drawer LIST across the foot, beside a LIST that
 *  is a column (taller than half the map), inside the safe area, clear of the zoom stack on the right. */
export const SNAP_PILL_BESIDE = 300;
export function snapPillPlace(o: { mapW: number; mapH: number; listW: number; listH: number; insets: { left: number; right: number; bottom: number } }):
    { bottom: number; left: number; right: number } {
  /* ★★ 12-17 (Stuart, the Mac app beside Edge: "in a weird looking place in the app and looks right on the web") — a LIST
   *  that leaves room beside it (≥ SNAP_PILL_BESIDE px of map to its right) keeps the pill at the FOOT, beside the list, as
   *  the web's place() does for a list that does not span the map; only a list across the foot lifts it above. */
  const col = o.listH > 0 && o.mapH > 0 && (o.listH > o.mapH * 0.5 || o.mapW - o.insets.left - o.listW >= SNAP_PILL_BESIDE);
  const bottom = o.listH > 0 && !col ? o.listH + 18 : Math.max(10, o.insets.bottom);
  const left = col ? Math.max(10 + o.insets.left, o.insets.left + o.listW + 10) : Math.max(10, o.insets.left);
  return { bottom, left, right: 52 + o.insets.right };
}
