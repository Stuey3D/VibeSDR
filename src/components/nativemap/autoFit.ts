/**
 * autoFit.ts — ★★ 12-15 the spot and HFDL maps' camera: the page's shared auto fit (VibeAutoFit / mapAutoFit.ts — every
 * station shown AND the receiver, kept so as they come and go, with ADS-B's hysteresis; a person's move pauses it; FIT
 * resumes it) — the same maths NativeTrackMap's camera uses (adsb().maths: cameraFor, AutoZoom, anyOutside), here as one
 * small object so both maps share it. The LIST's footprint (bottom-left) is kept clear of what is framed.
 */
import type { CameraRef } from '@maplibre/maplibre-react-native';
import { adsb, type View } from '../../mapkit/airSeaFeatures';

export const HYST = { slack: 0.3, inHyst: 0.6, inHold: 4000, centreFrac: 0.12, centreHold: 3000, minGap: 1500 };   // mapAutoFit.ts AUTOFIT_HYST
export const GLIDE_MS = 2200;
export type Auto = 'on' | 'paused' | 'off';
type Pt = { lat: number; lon: number };

export class AutoFit {
  auto: Auto = 'on';
  firstFit = true;
  busyUntil = 0;
  obst: { w: number; h: number } | null = null;
  private az: any = null;   // eslint-disable-line @typescript-eslint/no-explicit-any
  constructor(private o: { view: () => View | null; cam: () => CameraRef | null; animate: () => boolean; points: () => Pt[]; rx: () => Pt | null;
                           maxZoom: number; onState: () => void }) {}
  private inset() {
    const v = this.o.view(), ob = this.obst;
    if (!ob || !v || !v.w) return { l: 0, r: 0, t: 0, b: 0 };
    const i = adsb().maths.insetFor({ corner: 'bottom-left', w: ob.w, h: ob.h }, v.w, v.h);
    return { l: i.l, r: i.r, t: i.t, b: i.b };
  }
  /** a box of points framed (pad pt round them, no closer than maxZoom) */
  camFor(pts: Pt[], pad: number, maxZoom: number, rx: Pt | null = null): { center: Pt; zoom: number } | null {
    const v = this.o.view();
    if (!v || !pts.length) return null;
    const ins = this.inset();
    const cam = adsb().maths.cameraFor({ points: pts, rx, fit: true, w: Math.max(80, v.w - ins.l - ins.r), h: Math.max(80, v.h - ins.t - ins.b), pad, tileSize: 512, minZoom: 1.5, maxZoom });
    if (!cam) return null;
    const M = adsb().maths, ws = 512 * Math.pow(2, cam.zoom), c = M.merc(cam.center.lat, cam.center.lon);
    const cc = M.unmerc(c.x - (ins.l - ins.r) / 2 / ws, c.y - (ins.t - ins.b) / 2 / ws);
    return { center: { lat: cc.lat, lon: cc.lon }, zoom: cam.zoom };
  }
  target() {
    const pts = this.o.points();
    if (!pts.length) return null;
    const cam = this.camFor(pts, 48, this.o.maxZoom, this.o.rx());
    if (!cam) return null;
    const rx = this.o.rx();
    return { ...cam, pts: rx ? [...pts, rx] : pts };
  }
  glide(center: Pt, zoom: number, jump = false, ms = GLIDE_MS) {
    this.busyUntil = Date.now() + (jump ? 100 : ms + 100);
    const c = this.o.cam();
    if (!c) return;
    if (jump) c.jumpTo({ center: [center.lon, center.lat], zoom });
    else c.easeTo({ center: [center.lon, center.lat], zoom, duration: this.o.animate() ? ms : 0, easing: 'ease' });
  }
  fitNow() { const t = this.target(); if (t) { this.glide(t.center, t.zoom - HYST.slack, this.firstFit); this.firstFit = false; this.az?.reset(); } }
  /** once a second, while AUTO is on */
  tick() {
    const v = this.o.view();
    if (!v || this.auto !== 'on') return;
    const tg = this.target();
    if (!tg) return;
    if (this.firstFit) { this.fitNow(); return; }
    const M = adsb().maths;
    if (!this.az) this.az = new M.AutoZoom(HYST);
    const cur = { center: { lat: v.lat, lon: v.lon }, zoom: v.zoom };
    const outside = M.anyOutside(tg.pts, cur, v.w, v.h, 24, 512);
    const go = this.az.decide(Date.now(), cur, tg, outside, v.w, v.h, 512, Date.now() < this.busyUntil);
    if (go) this.glide(go.center, go.zoom);
  }
  pause() { if (this.auto === 'on') { this.auto = 'paused'; this.o.onState(); } }
  resume() { if (this.auto === 'paused') { this.auto = 'on'; this.az?.reset(); this.fitNow(); this.o.onState(); } }
  /** the page's __mapAuto.toggle: paused → resumed; else on ↔ off */
  toggle() {
    if (this.auto === 'paused') { this.resume(); return; }
    this.auto = this.auto === 'on' ? 'off' : 'on';
    if (this.auto === 'on') { this.az?.reset(); this.fitNow(); }
    this.o.onState();
  }
  fit() { this.auto = 'on'; this.az?.reset(); this.fitNow(); this.o.onState(); }
  footprint(w: number, h: number) { this.obst = w > 0 && h > 0 ? { w: w + 20, h: h + 20 } : null; }
}
