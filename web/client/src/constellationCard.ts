/* ★★ V12 beta98 THE CONSTELLATION CARD (web) — the PSK satellite decoders' symbol points and health, in the SATELLITE box
 * (docs/v12/CONSTELLATION.md; the server half is vibe_constellation.h, the words and the plan src/services/constellation.ts,
 * the app's twin src/components/ConstellationCard.tsx).
 *
 * ★ Cheap by construction: ONE canvas for the scatter (a fillRect a point — no DOM per point), one for the sparkline, drawn
 *   at most once per animation frame and only when a frame arrived; persistence = the last few frames drawn dimmer. The
 *   card asks the server for frames only while it is OPEN and on screen (setVisible) — closed, hidden, the box minimised,
 *   the tab in the background: {"on":false}, and the server copies nothing.
 * ★ The house style: the SATELLITE box's own keys and dim text; the points in the box's amber; faint rings where the
 *   clusters should be. Menu font (never the display font). A <button> for every control — the controller's D-pad and
 *   the keyboard reach them as they reach the box's other keys. */
import {
  CONSTELLATION_HELP, CONSTELLATION_OPEN_KEY, ConstPersist, constCodeText, constFramesText, constModeText, constPixels,
  constClusters, constShapeWords, constSnrText, constTargets, constVerdict, parseConstFrame, sparkPath, type ConstFrame, type ConstHealth,
} from '../../../src/services/constellation';

export const CONST_CSS = `
:is(#satPanel,#decBox) .sat-cst{margin-top:6px;border-top:1px solid var(--bar-border,var(--btn-border));padding-top:4px}
:is(#satPanel,#decBox) .sat-cst[hidden]{display:none}
:is(#satPanel,#decBox) .sat-cst .cst-h{display:flex;align-items:center;gap:6px;font-size:12px}
:is(#satPanel,#decBox) .sat-cst .cst-h button{min-height:28px;padding:1px 9px;font-size:11px;letter-spacing:.06em}
:is(#satPanel,#decBox) .sat-cst .cst-h .cst-v{color:var(--text-dim);overflow:hidden;text-overflow:ellipsis;white-space:nowrap;min-width:0;flex:1 1 auto}
:is(#satPanel,#decBox) .sat-cst .cst-b{display:grid;grid-template-columns:auto minmax(0,1fr);gap:4px 10px;align-items:start;margin-top:4px}
:is(#satPanel,#decBox) .sat-cst .cst-b[hidden]{display:none}
:is(#satPanel,#decBox) .sat-cst canvas.cst-sc{width:132px;height:132px;display:block;border:1px solid var(--btn-border);border-radius:6px}
#satPanel.big .sat-cst canvas.cst-sc{width:172px;height:172px}
:is(#satPanel,#decBox) .sat-cst .cst-r{min-width:0;font-size:12px;line-height:1.35;font-variant-numeric:tabular-nums}
:is(#satPanel,#decBox) .sat-cst .cst-l{display:flex;flex-wrap:wrap;gap:4px;margin:0 0 4px}
:is(#satPanel,#decBox) .sat-cst .cst-l span{display:inline-flex;align-items:center;gap:4px;border:1px solid var(--btn-border);border-radius:5px;padding:1px 5px;font-size:10px;letter-spacing:.05em}
:is(#satPanel,#decBox) .sat-cst .cst-l i{width:8px;height:8px;border-radius:50%;background:var(--btn-border);display:inline-block}
:is(#satPanel,#decBox) .sat-cst .cst-l .s1 i{background:var(--amber)}
:is(#satPanel,#decBox) .sat-cst .cst-l .s2 i{background:#5fd38a;box-shadow:0 0 4px #5fd38a}
:is(#satPanel,#decBox) .sat-cst canvas.cst-sp{width:100%;height:28px;display:block;margin:2px 0}
:is(#satPanel,#decBox) .sat-cst .cst-t{color:var(--text-dim);overflow-wrap:anywhere}
:is(#satPanel,#decBox) .sat-cst .cst-help{font-size:12px;color:var(--text-dim);margin-top:4px}
:is(#satPanel,#decBox) .sat-cst .cst-help[hidden]{display:none}
/* ★ a phone: still side by side, smaller — the card must never push the decoder's own picture out of the box */
@media (max-width:520px){:is(#satPanel,#decBox) .sat-cst canvas.cst-sc{width:96px;height:96px}:is(#satPanel,#decBox) .sat-cst .cst-r{font-size:11px;line-height:1.3}:is(#satPanel,#decBox) .sat-cst canvas.cst-sp{height:20px}:is(#satPanel,#decBox) .sat-cst .cst-l span{font-size:9px;padding:0 4px}}
/* ★ in the decoder box (a hand-started METEOR / FUNcube / ORBCOMM decoder): the box's own key style, a little room */
#decBox .sat-cst{margin:4px 6px 6px}
`;

export class ConstellationCard {
  readonly el: HTMLElement;
  private body: HTMLElement; private sc: HTMLCanvasElement; private sp: HTMLCanvasElement;
  private lights: HTMLElement; private snr: HTMLElement; private mode: HTMLElement; private code: HTMLElement; private frames: HTMLElement;
  private verdictEl: HTMLElement; private help: HTMLElement; private toggle: HTMLButtonElement;
  private persist = new ConstPersist();
  private last: ConstFrame | null = null;
  private hist: Array<number | null> = [];
  private dirty = false; private raf = 0;
  private openPref = true;
  private shown = false;          // the box shows the card (a supported decoder, the box visible)
  private wanted = false;         // what we last told the server
  private key = '';               // the words last written (written only when they change)
  /** `want(on)` tells the server (the decoder socket) to start / stop the frames. */
  /** `btnClass`: the host box's key class (the decoder box's "btn"; the SATELLITE box styles bare buttons). */
  constructor(private want: (on: boolean) => void, btnClass = '') {
    try { this.openPref = localStorage.getItem(CONSTELLATION_OPEN_KEY) !== '0'; } catch { /* private window: open */ }
    this.el = document.createElement('div');
    this.el.className = 'sat-cst'; this.el.hidden = true;
    this.el.innerHTML = `<div class="cst-h"><button data-cst="tog" aria-expanded="true" title="The symbol points and how far down the decoder the signal gets">SIGNAL</button>`
      + `<span class="cst-v" data-c="verdict"></span><button data-cst="help" aria-expanded="false" title="What this shows" aria-label="What this shows">?</button></div>`
      + `<div class="cst-b" data-c="body"><canvas class="cst-sc" width="344" height="344" role="img" aria-label="Constellation: the received symbol points"></canvas>`
      + `<div class="cst-r"><div class="cst-l" data-c="lights"></div><div data-c="snr"></div>`
      + `<canvas class="cst-sp" width="480" height="56" role="img" aria-label="Signal over the last minute"></canvas>`
      + `<div class="cst-t" data-c="mode"></div><div class="cst-t" data-c="code"></div><div class="cst-t" data-c="frames"></div></div></div>`
      + `<div class="cst-help" data-c="help" hidden>${CONSTELLATION_HELP}</div>`;
    if (btnClass) for (const b of Array.from(this.el.querySelectorAll('button'))) b.classList.add(btnClass);
    const q = (n: string) => this.el.querySelector(`[data-c="${n}"]`) as HTMLElement;
    this.body = q('body'); this.lights = q('lights'); this.snr = q('snr'); this.mode = q('mode'); this.code = q('code'); this.frames = q('frames');
    this.verdictEl = q('verdict'); this.help = q('help');
    this.sc = this.el.querySelector('canvas.cst-sc') as HTMLCanvasElement;
    this.sp = this.el.querySelector('canvas.cst-sp') as HTMLCanvasElement;
    this.toggle = this.el.querySelector('[data-cst="tog"]') as HTMLButtonElement;
    this.el.addEventListener('click', (e) => {
      const b = (e.target as HTMLElement).closest('button[data-cst]') as HTMLButtonElement | null;
      if (!b) return;
      e.stopPropagation();
      if (b.dataset.cst === 'tog') { this.openPref = !this.openPref; try { localStorage.setItem(CONSTELLATION_OPEN_KEY, this.openPref ? '1' : '0'); } catch { /* fine */ } this.sync(); }
      else if (b.dataset.cst === 'help') { this.help.hidden = !this.help.hidden; b.setAttribute('aria-expanded', String(!this.help.hidden)); }
    });
    document.addEventListener('visibilitychange', () => this.sync());
  }
  /** The box shows the card now (a PSK satellite decoder runs and the box is open and on screen) — or not. */
  setShown(on: boolean) { if (on === this.shown) return; this.shown = on; if (!on) { this.persist.clear(); this.last = null; this.hist = []; this.key = ''; } this.sync(); }
  /** The decoder socket came back (a reconnect, a new attach): the server forgot us — ask again if we want it. */
  resubscribe() { if (this.wanted) this.want(true); }
  get streaming(): boolean { return this.wanted; }
  /** On screen now (whatever the open / shut choice) — the decoder box's card stands aside while the SATELLITE box shows one. */
  get visible(): boolean { return this.shown; }
  /** The CSS once (the SATELLITE box adds it with its own; a page with only a decoder box needs it too). */
  static ensureCss() {
    if (document.getElementById('constCardCss')) return;
    const st = document.createElement('style'); st.id = 'constCardCss'; st.textContent = CONST_CSS; document.head.appendChild(st);
  }
  private sync() {
    this.el.hidden = !this.shown;
    this.body.hidden = !this.openPref;
    this.toggle.setAttribute('aria-expanded', String(this.openPref));
    this.toggle.classList.toggle('on', this.openPref);
    const w = this.shown && this.openPref && !document.hidden;
    if (w !== this.wanted) { this.wanted = w; this.want(w); }
    if (!this.openPref && this.shown) this.verdictEl.textContent = this.last ? constVerdict(this.last.health) : '';
  }
  /** A binary frame from the decoder socket (op 0xC5). */
  frame(buf: ArrayBuffer) {
    if (!this.wanted) return;
    const f = parseConstFrame(buf);
    if (!f) return;
    this.last = f;
    this.persist.push(f.pts);
    if (f.health.hist.length) this.hist = f.health.hist;
    this.dirty = true;
    if (!this.raf) this.raf = requestAnimationFrame(() => { this.raf = 0; this.draw(); });
  }
  private ink(): { pt: string; dim: string; text: string } {
    const cs = getComputedStyle(this.el);
    return { pt: cs.getPropertyValue('--amber').trim() || '#ffb000', dim: cs.getPropertyValue('--text-dim').trim() || '#8a8170', text: cs.getPropertyValue('--btn-text').trim() || '#e8dcc0' };
  }
  private draw() {
    if (!this.dirty || !this.last || this.el.hidden) return;
    this.dirty = false;
    const f = this.last, h = f.health, ink = this.ink();
    // ── the scatter ──
    const c = this.sc.getContext('2d');
    if (c) {
      const S = this.sc.width;
      c.clearRect(0, 0, S, S);
      c.strokeStyle = ink.dim; c.globalAlpha = 0.35; c.lineWidth = 1;
      c.beginPath(); c.moveTo(S / 2, 0); c.lineTo(S / 2, S); c.moveTo(0, S / 2); c.lineTo(S, S / 2); c.stroke();
      c.strokeStyle = ink.text; c.globalAlpha = 0.45; c.lineWidth = 2; c.setLineDash([6, 6]);
      for (const [x, y] of constTargets(f.clusters, S)) { c.beginPath(); c.arc(x, y, S * 0.07, 0, 2 * Math.PI); c.stroke(); }
      c.setLineDash([]);
      c.fillStyle = ink.pt;
      const r = Math.max(2, Math.round(S / 120));
      for (const L of this.persist.layers()) {
        c.globalAlpha = L.alpha * 0.85;
        const px = constPixels(L.pts, f.scale, S);
        for (let i = 0; i < px.length; i += 2) c.fillRect(px[i] - r / 2, px[i + 1] - r / 2, r, r);
      }
      c.globalAlpha = 1;
      // ★ the scatter in words for a screen reader (and its figures, which the end-to-end test reads)
      const cs = constClusters(f.pts, f.clusters);
      this.sc.setAttribute('aria-label', `Constellation: ${constShapeWords(f.pts, f.clusters)} (${f.clusters} expected)`);
      this.sc.dataset.evm = cs.evm.toFixed(1); this.sc.dataset.balance = cs.balance.toFixed(2); this.sc.dataset.clusters = String(f.clusters);
      this.sc.dataset.frames = String((Number(this.sc.dataset.frames) || 0) + 1);
    }
    // ── the sparkline ──
    const s = this.sp.getContext('2d');
    if (s) {
      const W = this.sp.width, H = this.sp.height;
      s.clearRect(0, 0, W, H);
      const plan = sparkPath(this.hist, W, H);
      if (h.need != null) { s.strokeStyle = ink.dim; s.globalAlpha = 0.6; s.setLineDash([4, 4]); s.beginPath(); const y = plan.needY(h.need); s.moveTo(0, y); s.lineTo(W, y); s.stroke(); s.setLineDash([]); }
      if (plan.d) { s.globalAlpha = 1; s.strokeStyle = ink.pt; s.lineWidth = 2; s.stroke(new Path2D(plan.d)); }
    }
    this.words(h);
  }
  private words(h: ConstHealth) {
    const lights = h.lights.map((l) => `<span class="s${l.state}" title="${l.name}: ${l.state === 2 ? 'locked' : l.state === 1 ? 'part of the way' : 'not yet'}"><i></i>${l.name}</span>`).join('');
    const k = [lights, constSnrText(h), constModeText(h), constCodeText(h), constFramesText(h), constVerdict(h)].join('\n');
    if (k === this.key) return;
    this.key = k;
    this.lights.innerHTML = lights;
    this.snr.textContent = constSnrText(h);
    this.mode.textContent = constModeText(h);
    const code = constCodeText(h); this.code.textContent = code; this.code.hidden = !code;
    this.frames.textContent = constFramesText(h);
    this.verdictEl.textContent = constVerdict(h);
  }
}
