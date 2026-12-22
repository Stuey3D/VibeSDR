/**
 * mapSnapWeb.ts — ★★★ 12-15 SNAP on the web's AIR & SEA map (TrackView, mapChrome.ts): the app's (NativeTrackMap +
 * src/mapkit/mapSnap.ts — the one rule), drawn with this page's map. Each NEW HFDL / DSC position: the map's own camera
 * animation (the compat map's flyToBounds = MapLibre fitBounds with a duration, as the UberSDR HFDL page flies on the GPU
 * map; Leaflet's flyToBounds on the fallback) to the aircraft + its ground station (the ship + the receiver), the layers'
 * OWN arrival rings once it lands (adsblayer ring / tracklayer ring — never a second set, never twice), a breathing glow on
 * it and its station, and the latest pill at the foot.
 *
 *   · AUTO IS SNAP (Stuart 12-15): while there is HFDL / DSC on the map the MAP card's AUTO key (the auto fit's button) is
 *     SNAP's — on = follow the latest, off = the camera stays put — and the auto fit is held (paused) so nothing else moves
 *     the camera; FIT frames everything once and the hold comes straight back. None on the map: AUTO is the auto fit again.
 *   · NOTHING MOVES UNDER A FLIGHT: the data that arrives while it flies waits (TrackView.feed asks deferFeed) and is drawn
 *     as the camera lands.
 *   · A HAND ON THE MAP (pointer down, wheel) holds SNAP for SNAP_HOLD_MS — the pill and the glow still follow.
 */
import {
  SnapTracker, SnapHome, SNAP_BOX_MS, snapCands, snapFrame, snapPillWords, SNAP_STORE, autoChoiceStored, autoChoiceStore,
  autoChoicePress, autoLatestLabel, autoFitLabel, type AutoChoice, SNAP_PRIME_MS, SNAP_WHAT, SNAP_HFDL_RGB, HFDL_PAD_PT,
  type SnapCand,
} from '../../../src/mapkit/mapSnap';

export interface WebSnapHost {
  host: HTMLElement;
  btn: HTMLButtonElement;
  /** ★★★ 12-21 the second key — AUTO · latest HFDL — beside the fit's (shown only where there is something to follow) */
  snapBtn: HTMLButtonElement;
  /** FIT TO's layer by name ('ADS-B'), or '' — the fit key's words */
  fitWhat: () => string;
  map: () => any;                       // eslint-disable-line @typescript-eslint/no-explicit-any
  L: () => any;                         // eslint-disable-line @typescript-eslint/no-explicit-any
  af: () => any;                        // eslint-disable-line @typescript-eslint/no-explicit-any
  acLayer: () => any;                   // eslint-disable-line @typescript-eslint/no-explicit-any
  layer: () => any;                     // eslint-disable-line @typescript-eslint/no-explicit-any
  /** an item's aircraft address (the ADS-B layer draws it), else undefined */
  hexOf: (key: string) => string | undefined;
  /** the foot's obstacles in client px (the LIST drawer / column, the chips, the bottom-right stack) */
  chrome: () => Array<{ l: number; t: number; r: number; b: number }>;
  /** the open LIST card's rect (client px), or null */
  listRect: () => { l: number; t: number; r: number; b: number } | null;
  insetB: () => number;
  /** the held data, drawn now (the camera landed) */
  refeed: (items: any[]) => void;     // eslint-disable-line @typescript-eslint/no-explicit-any
  select: (key: string) => void;
  /** the auto fit's state changed (the MAP chip) */
  changed: () => void;
}

let cssDone = false;
function addCss() {
  if (cssDone) return;
  cssDone = true;
  const st = document.createElement('style');
  st.textContent = '.snapGlowMk{pointer-events:none !important;z-index:0}'
    // ★★ 12-16 Stuart: "on a crowded section of the map its very difficult to see what the zoom is trying to highlight" — a
    //   bigger, brighter breath and a steady WHITE TARGET RING (white: the aircraft are HFDL orange; a dark edge so it reads on land, sea and a crowd), as the app
    //   (SnapMarks nm-snap-target). The ring is a sibling, so the breath's opacity never dims it.
    + '.snapGlow{position:absolute;left:50%;top:50%;width:60px;height:60px;margin:-30px 0 0 -30px;border-radius:50%;pointer-events:none;'
    + 'background:radial-gradient(circle,rgba(var(--sc),.15) 20%,rgba(var(--sc),.9) 42%,rgba(var(--sc),0) 70%);animation:snapBreath 1.2s ease-in-out infinite;will-change:opacity}'
    + '.snapGlow.gs{width:68px;height:68px;margin:-34px 0 0 -34px}'
    + '.snapRing{position:absolute;left:50%;top:50%;width:44px;height:44px;margin:-22px 0 0 -22px;border-radius:50%;pointer-events:none;box-sizing:border-box;'
    + 'border:3px solid #fff;box-shadow:0 0 0 1.5px rgba(0,0,0,.7),inset 0 0 0 1.5px rgba(0,0,0,.7)}'
    + '.snapRing.gs{width:50px;height:50px;margin:-25px 0 0 -25px}'
    + '@keyframes snapBreath{0%,100%{opacity:.35}50%{opacity:.95}}'
    + '@media (prefers-reduced-motion:reduce){.snapGlow{animation:none;opacity:.7}}'
    + '.snapPill{position:absolute;z-index:5;display:flex;justify-content:center;pointer-events:none;transition:bottom .2s ease,left .2s ease}'
    + '.snapPill button{pointer-events:auto;display:flex;align-items:baseline;gap:8px;max-width:100%;overflow:hidden;white-space:nowrap;background:rgba(9,6,2,.93);'
    + 'border:1px solid rgba(255,180,60,.30);border-radius:20px;padding:6px 14px;font:14px/1.2 ui-monospace,Menlo,monospace;letter-spacing:1px;color:rgb(255,180,60);cursor:pointer}'
    + '.snapPill .tg{font-size:13px;color:rgba(255,180,60,.70);overflow:hidden;text-overflow:ellipsis;min-width:0}'
    + '.snapPill .ta{font-size:12px;color:rgba(255,180,60,.60)}';
  document.head.appendChild(st);
}
const reduced = () => { try { return matchMedia('(prefers-reduced-motion: reduce)').matches; } catch { return false; } };

export class WebSnap {
  private tr = new SnapTracker();
  /** ★★★ 12-21 who owns the camera where there is something to follow (mapSnap.ts AutoChoice) — one at a time */
  choice: AutoChoice = 'snap';
  /** SNAP flies (the follow key is lit) */
  get on(): boolean { return this.choice === 'snap'; }
  private kinds = { hfdl: false, dsc: false };
  /** ★★★ AUTO is SNAP: there is HFDL / DSC on the map to follow (the auto fit is held) */
  mode = false;
  private bornAt = Date.now();
  private flyUntil = 0;
  private deferred: any[] | null = null;   // eslint-disable-line @typescript-eslint/no-explicit-any
  private latest: SnapCand | null = null;
  private glows: any[] = [];               // eslint-disable-line @typescript-eslint/no-explicit-any
  private glowKey = '';
  private pill: HTMLElement;
  private ageT = 0;
  private landT = 0;
  /** ★★ 12-16 SNAP goes HOME a few seconds after it lands (SnapHome, SNAP_FOCUS_MS): the view the first flight left */
  private home = new SnapHome<{ lat: number; lng: number; z: number }>();
  private homeT = 0;
  /** the pill pressed: its item's card opens once the camera lands (the layers' own focus would move the camera too) */
  private selAfter = '';
  constructor(private h: WebSnapHost) {
    addCss();
    try { this.choice = autoChoiceStored(localStorage.getItem(SNAP_STORE)); } catch { this.choice = 'snap'; }
    this.pill = document.createElement('div');
    this.pill.className = 'snapPill'; this.pill.hidden = true;
    this.pill.innerHTML = '<button type="button"><span class="tf"></span><span class="tg"></span><span class="ta"></span></button>';
    (this.pill.firstChild as HTMLButtonElement).onclick = () => { const c = this.latest; if (!c) return; this.selAfter = c.key; this.fly(c); };
    h.host.appendChild(this.pill);
    // ★★★ 12-21 the two keys, caught before the auto fit's own click (capture, on their row): one owner at a time
    h.btn.parentElement?.addEventListener('click', (e) => {
      if (!this.mode || !(e.target instanceof Node)) return;
      if (h.snapBtn.contains(e.target)) { e.stopPropagation(); this.press('snap'); }
      else if (h.btn.contains(e.target)) { e.stopPropagation(); this.press('fit'); }
    }, true);
  }
  /** the camera's owner in words (the MAP chip's title, the keys' titles) */
  words(): string {
    const latest = autoLatestLabel(this.kinds), fit = autoFitLabel(this.h.fitWhat());
    return this.choice === 'snap' ? `${latest} is on \u2014 the camera goes to the newest ${SNAP_WHAT} as it is heard, then back to the view it left; press it again to leave the camera be, or ${fit} to keep the layer in view instead`
      : this.choice === 'fit' ? `${fit} is on \u2014 the camera glides to keep it in view; new positions glow but are not flown to (${latest} does that)`
      : `Neither AUTO is on \u2014 the camera stays where it is`;
  }
  /** ★★★ 12-21 the two keys drawn (over the auto fit's own paint of its key), or the one AUTO handed back */
  private paint() {
    const b = this.h.btn, k = this.h.snapBtn;
    if (!this.mode) {
      k.hidden = true;
      if (b.dataset.snap) { delete b.dataset.snap; b.textContent = 'AUTO'; }
      return;
    }
    k.hidden = false;
    k.textContent = autoLatestLabel(this.kinds);
    k.classList.toggle('on', this.choice === 'snap');
    k.setAttribute('aria-pressed', String(this.choice === 'snap')); k.title = this.words();
    b.dataset.snap = '1'; b.textContent = autoFitLabel(this.h.fitWhat());
    if (this.choice !== 'fit') { b.classList.remove('on', 'paused'); b.setAttribute('aria-pressed', 'false'); }   // the fit's own paint, while it is not the owner
    b.title = this.words();
  }
  /** a key pressed: the lit one → off, the other → it (and the camera goes there at once) */
  press(k: 'snap' | 'fit') {
    this.choice = autoChoicePress(this.choice, k);
    if (this.choice !== 'snap') { this.home.touch(); clearTimeout(this.homeT); }
    try { localStorage.setItem(SNAP_STORE, autoChoiceStore(this.choice)); } catch { /* private */ }
    try {
      const af = this.h.af();
      if (this.choice === 'fit') { af?.resume?.(); af?.fitNow?.(); } else this.hold();
    } catch (e) { console.error('[snap] press', e); }
    this.paint(); this.h.changed();
  }
  /** the auto fit held while it is not the camera's owner — FIT's one frame (or anything else) let it run: hold it again */
  private hold() {
    if (this.choice === 'fit') return;
    try { const af = this.h.af(), st = af?.state?.(); if (st?.on && !st.paused) af.pause(); } catch (e) { console.error('[snap] hold', e); }
  }
  /** HFDL / DSC came or went: AUTO becomes SNAP's (the opening frame stays the auto fit's) or the auto fit again */
  private setMode(any: boolean) {
    if (any === this.mode) return;
    this.mode = any;
    try {
      const af = this.h.af();
      if (any) { if (Date.now() - this.bornAt < SNAP_PRIME_MS || this.choice === 'fit') af?.fitNow?.(); else this.hold(); }
      else { const st = af?.state?.(); if (st?.on && st.paused) af.resume(); }
    } catch (e) { console.error('[snap] mode', e); }
    this.hold();
    this.paint(); this.h.changed();
  }
  /** the auto fit changed (its paint ran): keep it held, keep AUTO SNAP's */
  afChanged() {
    if (!this.mode) return;
    this.hold(); this.paint();
  }
  touch() { this.tr.touch(Date.now()); this.home.touch(); clearTimeout(this.homeT); }   // ★ a hand on the map: the view is theirs, no going home
  /** the camera now, as the map's own (Leaflet) zoom */
  private camNow(): { lat: number; lng: number; z: number } | null {
    try { const m = this.h.map(), c = m?.getCenter?.(), z = m?.getZoom?.(); return c && Number.isFinite(z) ? { lat: c.lat, lng: c.lng, z } : null; } catch { return null; }
  }
  /** ★★ 12-16 back to the view the first flight left (Stuart: "time out after a few seconds and return to the full zoomed out level") */
  private homeSoon() {
    clearTimeout(this.homeT);
    const due = this.home.dueIn(Date.now());
    if (due == null) return;
    this.homeT = window.setTimeout(() => {
      if (this.tr.held(Date.now()) || !this.on) { this.home.touch(); return; }
      const v = this.home.take(), map = this.h.map();
      if (!v || !map) return;
      const ms = reduced() ? 0 : SNAP_BOX_MS;
      this.flyUntil = Date.now() + ms + 400;
      let done = false;
      const end = () => {
        if (done) return; done = true; this.flyUntil = 0;
        const d = this.deferred; this.deferred = null;
        if (d) { try { this.h.refeed(d); } catch (e) { console.error('[snap] refeed', e); } }
      };
      try { map.once('moveend', end); } catch { /* none */ }
      window.setTimeout(end, ms + 700);
      try { map.flyTo([v.lat, v.lng], v.z, { duration: ms / 1000, animate: ms > 0 }); } catch (e) { console.error('[snap] home', e); end(); }
    }, due);
  }

  get flying(): boolean { return Date.now() < this.flyUntil; }
  /** TrackView.feed: true = held until the camera lands */
  deferFeed(items: any[]): boolean {   // eslint-disable-line @typescript-eslint/no-explicit-any
    if (!this.flying) return false;
    this.deferred = items;
    return true;
  }
  /** the items drawn (the map's own feed) */
  items(items: readonly unknown[]) {
    const cs = snapCands(items);
    const kinds = { hfdl: cs.some((c) => c.kind === 'hfdl'), dsc: cs.some((c) => c.kind === 'dsc') };
    if (kinds.hfdl !== this.kinds.hfdl || kinds.dsc !== this.kinds.dsc) { this.kinds = kinds; this.paint(); }
    const r = this.tr.update(cs, Date.now());
    this.setMode(r.any);
    this.latest = r.latest;
    this.pillSync();
    if (!r.arrived) { this.glowSync(); return; }
    if (r.fly && this.on) this.fly(r.arrived);
    else { this.glowSync(); this.ring(r.arrived); }
  }
  private fly(c: SnapCand) {
    const map = this.h.map(), L = this.h.L();
    if (!map || !L) { this.selNow(); return; }
    const f = snapFrame(c);
    clearTimeout(this.homeT); this.home.leave(this.camNow());   // ★★ 12-16 the view to go back to (the first flight's)
    if (this.selAfter) this.home.touch();   // ★ the PILL pressed: they asked to see it — it stays (its card opens)
    this.hold();   // ★ nothing else moves the camera while AUTO follows
    const ms = reduced() ? 0 : f.ms;
    this.flyUntil = Date.now() + ms + 400;
    let landed = false;
    const land = () => { if (landed) return; landed = true; clearTimeout(this.landT); this.flyUntil = 0; this.landed(c); };
    try { map.once('moveend', land); } catch { /* none */ }
    this.landT = window.setTimeout(land, ms + 700);
    const pt = (x: number, y: number) => (L.point ? L.point(x, y) : { x, y });
    // ★ the LIST drawer's height kept clear (the fit's own obstacle rule)
    const lr = this.h.listRect(), hr = this.h.host.getBoundingClientRect();
    const padB = HFDL_PAD_PT + (lr && lr.r - lr.l > hr.width * 0.5 ? Math.max(0, hr.bottom - lr.t) : 0);
    const padL = HFDL_PAD_PT + (lr && lr.r - lr.l <= hr.width * 0.5 ? Math.max(0, lr.r - hr.left) : 0);
    try {
      // ★ Leaflet zooms (the compat map's offset): the GL zoom + 1
      if (f.pts) map.flyToBounds(L.latLngBounds(f.pts.map((p) => [p.lat, p.lon])), { maxZoom: f.maxZoom + 1, duration: ms / 1000, animate: ms > 0,
                                                                                       paddingTopLeft: pt(padL, HFDL_PAD_PT), paddingBottomRight: pt(HFDL_PAD_PT, padB) });
      else map.flyTo([c.lat, c.lon], f.zoom + 1, { duration: ms / 1000, animate: ms > 0 });
    } catch (e) { console.error('[snap] fly', e); land(); }
  }
  private landed(c: SnapCand) {
    const d = this.deferred;
    this.deferred = null;
    if (d) { try { this.h.refeed(d); } catch (e) { console.error('[snap] refeed', e); } }
    this.glowSync();
    this.ring(c);
    this.selNow();
    this.home.landed(Date.now()); this.homeSoon();
  }
  private selNow() { const k = this.selAfter; this.selAfter = ''; if (k) { try { this.h.select(k); } catch (e) { console.error('[snap] select', e); } } }
  /** ★ the layers' own arrival rings — never a second set, never twice (they skip one still ringing) */
  private ring(c: SnapCand) {
    try {
      const hex = this.h.hexOf(c.key);
      if (hex) this.h.acLayer()?.ring?.(hex); else this.h.layer()?.ring?.(c.key);
    } catch (e) { console.error('[snap] ring', e); }
  }
  private glowSync() {
    const c = this.latest, map = this.h.map(), L = this.h.L();
    const k = c && map && L ? `${c.key}|${c.lat}|${c.lon}|${c.gs ? c.gs.lat + ',' + c.gs.lon : ''}` : '';
    if (k === this.glowKey) return;
    this.glowKey = k;
    for (const g of this.glows) { try { g.remove(); } catch { /* gone */ } }
    this.glows = [];
    if (!c || !k) return;
    const rgb = c.rgb || SNAP_HFDL_RGB;
    // ★ 12-16 under the other MARKERS on Leaflet (-1000), never under the MAP: on the GPU map (vibemapgl-compat) a marker's
    //   offset IS its z-index inside the canvas container, so -1000 put both glows beneath the opaque canvas — the ground
    //   station never glowed (Stuart 12-16); the aircraft only seemed to, by the layer's own breath. The glow's centre is
    //   clear, so above the canvas it rings the icon without covering it.
    let gpu = false;
    try { gpu = !!map.getContainer?.()?.classList?.contains('maplibregl-map'); } catch { /* Leaflet */ }
    const put = (lat: number, lon: number, gs: boolean) => {
      try {
        const icon = L.divIcon({ className: 'snapGlowMk', html: `<div class="snapGlow${gs ? ' gs' : ''}" style="--sc:${rgb}"></div><div class="snapRing${gs ? ' gs' : ''}" style="--sc:${rgb}"></div>`, iconSize: [0, 0] });
        this.glows.push(L.marker([lat, lon], { icon, interactive: false, keyboard: false, zIndexOffset: gpu ? 1 : -1000 }).addTo(map));
      } catch (e) { console.error('[snap] glow', e); }
    };
    put(c.lat, c.lon, false);
    if (c.kind === 'hfdl' && c.gs) put(c.gs.lat, c.gs.lon, true);
  }
  private pillSync() {
    const c = this.latest;
    this.pill.hidden = !c;
    if (!c) { clearInterval(this.ageT); this.ageT = 0; return; }
    const w = this.h.host.clientWidth || 1000;
    const words = snapPillWords(c, Date.now(), w), i = words.lastIndexOf(' · ');
    const head = words.slice(0, i), age = words.slice(i + 3), v = head.indexOf(' via ');
    (this.pill.querySelector('.tf') as HTMLElement).textContent = v >= 0 ? head.slice(0, v) : head;
    (this.pill.querySelector('.tg') as HTMLElement).textContent = v >= 0 ? head.slice(v + 1) : '';
    (this.pill.querySelector('.ta') as HTMLElement).textContent = age;
    (this.pill.firstChild as HTMLElement).setAttribute('aria-label', `Latest ${c.kind === 'hfdl' ? 'flight' : 'DSC position'}: ${words}. Show it`);
    if (!this.ageT) this.ageT = window.setInterval(() => this.pillSync(), 15_000);
    this.place();
  }
  /** ★ the pill's place: the foot, inside the safe area; above a drawer LIST, beside a column; clear of the corner chips */
  place() {
    if (this.pill.hidden) return;
    const m = this.h.host.getBoundingClientRect();
    if (!m.width) return;
    let bottom = Math.max(10, this.h.insetB() + 10);
    const lr = this.h.listRect();
    if (lr && lr.r - lr.l > m.width * 0.5) bottom = Math.max(bottom, Math.round(m.bottom - lr.t + 10));
    const y1 = m.bottom - bottom, y0 = y1 - 40, mid = m.left + m.width / 2;
    let left = m.left + 10, right = m.right - 10;
    for (const o of this.h.chrome()) {
      if (o.b <= y0 || o.t >= y1) continue;                 // not in the pill's band
      if ((o.l + o.r) / 2 < mid) left = Math.max(left, o.r + 8); else right = Math.min(right, o.l - 8);
    }
    if (right - left < 160) { left = m.left + 10; right = m.right - 10; }
    this.pill.style.bottom = `${Math.round(bottom)}px`;
    this.pill.style.left = `${Math.round(left - m.left)}px`;
    this.pill.style.right = `${Math.round(m.right - right)}px`;
  }
  /** the map went away */
  reset() {
    for (const g of this.glows) { try { g.remove(); } catch { /* gone */ } }
    this.glows = []; this.glowKey = '';
    this.tr = new SnapTracker(); this.latest = null; this.deferred = null; this.flyUntil = 0; this.bornAt = Date.now();
    this.mode = false; this.paint();
    clearTimeout(this.landT); clearInterval(this.ageT); this.ageT = 0;
    clearTimeout(this.homeT); this.home = new SnapHome();
    this.pill.hidden = true;
  }
}
