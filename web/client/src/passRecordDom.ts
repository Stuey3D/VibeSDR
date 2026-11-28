/* ★★ V12 beta98 THE PASS RECORD in the gallery viewer (web) — a satellite pass's health timeline and its constellation
 * snapshots (vibe_constellation.h PassRecord; parsed by src/services/constellation.ts parsePassRecord; the app draws the
 * same in src/components/PassRecordView.tsx). Shown above a METEOR picture whose pass has a record ("hl"), and above the
 * short report a pass with NO picture leaves — so a failed pass shows why: heard but never locked (a ring), too weak (fat
 * clusters touching), a fade or a gain step in the timeline.
 * ★ Canvas only (one for the timeline, one per snapshot); drawn once per open, and again only if the width changes. */
import {
  PASS_STAGES, constPixels, constTargets, parsePassRecord, passRecordOfItem, passRuns, passSnapCaption, passSummaryText, type PassRecord,
} from '../../../src/services/constellation';

const CSS = `
#galPass{margin:6px 0 8px;font-size:12px}
#galPass[hidden]{display:none}
#galPass .gp-s{color:var(--text-dim);margin:2px 0 4px}
#galPass canvas.gp-t{width:100%;height:118px;display:block;border:1px solid var(--btn-border);border-radius:6px}
#galPass .gp-k{display:flex;flex-wrap:wrap;gap:4px 12px;color:var(--text-dim);font-size:11px;margin:3px 0 6px}
#galPass .gp-k i{display:inline-block;width:10px;height:4px;margin-right:4px;vertical-align:2px;border-radius:2px}
#galPass .gp-snaps{display:flex;flex-wrap:wrap;gap:10px}
#galPass .gp-snap{display:flex;flex-direction:column;align-items:center;gap:2px;max-width:180px}
#galPass .gp-snap canvas{width:150px;height:150px;border:1px solid var(--btn-border);border-radius:6px}
#galPass .gp-snap span{color:var(--text-dim);font-size:11px;text-align:center}
`;
const STAGE_INK = ['#8fb3ff', '#c99bff', '#ffd166', '#5fd38a'];

function ink(el: HTMLElement) {
  const cs = getComputedStyle(el);
  return { pt: cs.getPropertyValue('--amber').trim() || '#ffb000', dim: cs.getPropertyValue('--text-dim').trim() || '#8a8170' };
}
export function passRecordEl(): HTMLElement {
  let el = document.getElementById('galPass');
  if (el) return el;
  if (!document.getElementById('galPassCss')) { const st = document.createElement('style'); st.id = 'galPassCss'; st.textContent = CSS; document.head.appendChild(st); }
  el = document.createElement('div'); el.id = 'galPass'; el.hidden = true;
  el.setAttribute('role', 'group'); el.setAttribute('aria-label', 'The pass record: the signal each second and the symbol points');
  // ★ above the item itself: the picture, or the report of a pass with no picture
  (document.getElementById('galQual') ?? document.getElementById('galWrap') ?? document.getElementById('galImgWrap'))?.before(el);
  return el;
}
/** Draw `r` into the viewer's pass-record block. */
export function drawPassRecord(el: HTMLElement, r: PassRecord) {
  const { pt, dim } = ink(el);
  el.innerHTML = `<div class="gp-s"></div><canvas class="gp-t" width="900" height="236" role="img" aria-label="The signal over the pass, and which stages held"></canvas>`
    + `<div class="gp-k"><span><i style="background:${pt}"></i>SNR</span>${r.need != null ? `<span><i style="background:${dim}"></i>needed (dashed)</span>` : ''}`
    + PASS_STAGES.map((s, k) => `<span><i style="background:${STAGE_INK[k]}"></i>${s.name}</span>`).join('') + `</div><div class="gp-snaps"></div>`;
  (el.querySelector('.gp-s') as HTMLElement).textContent = passSummaryText(r) + (r.verdict ? ` · ${r.verdict}` : '');
  // ── the timeline: SNR on top, a lane per stage under it ──
  const cv = el.querySelector('canvas.gp-t') as HTMLCanvasElement, c = cv.getContext('2d');
  if (c && r.secs > 0) {
    const W = cv.width, H = cv.height, lanes = PASS_STAGES.length, laneH = 12, top = H - lanes * (laneH + 3) - 4;
    let lo = 0, hi = 15;
    for (const v of r.snr) if (v != null) { lo = Math.min(lo, Math.floor(v)); hi = Math.max(hi, Math.ceil(v)); }
    const x = (s: number) => (s / Math.max(1, r.secs - 1)) * (W - 1);
    const y = (v: number) => top - 4 - ((v - lo) / Math.max(1, hi - lo)) * (top - 12);
    c.clearRect(0, 0, W, H);
    c.fillStyle = dim; c.globalAlpha = 0.8; c.font = '18px system-ui,sans-serif';
    c.fillText(`${hi} dB`, 6, 20); c.fillText(`${lo} dB`, 6, top - 6);
    if (r.need != null) { c.strokeStyle = dim; c.setLineDash([6, 6]); c.beginPath(); c.moveTo(0, y(r.need)); c.lineTo(W, y(r.need)); c.stroke(); c.setLineDash([]); }
    c.globalAlpha = 1; c.strokeStyle = pt; c.lineWidth = 2; c.beginPath();
    let pen = false;
    r.snr.forEach((v, i) => { if (v == null) { pen = false; return; } if (pen) c.lineTo(x(i), y(v)); else c.moveTo(x(i), y(v)); pen = true; });
    c.stroke();
    PASS_STAGES.forEach((s, k) => {
      const ly = top + k * (laneH + 3);
      c.fillStyle = dim; c.globalAlpha = 0.18; c.fillRect(0, ly, W, laneH);
      c.globalAlpha = 0.95; c.fillStyle = STAGE_INK[k];
      for (const [a, b] of passRuns(r.flags, s.bit)) c.fillRect(x(a), ly, Math.max(2, x(b) - x(a)), laneH);
    });
    c.globalAlpha = 1;
    for (const sn of r.snaps) { c.strokeStyle = dim; c.setLineDash([2, 4]); c.beginPath(); c.moveTo(x(sn.t), 0); c.lineTo(x(sn.t), top); c.stroke(); c.setLineDash([]); }
  }
  // ── the snapshots ──
  const host = el.querySelector('.gp-snaps') as HTMLElement;
  for (const sn of r.snaps) {
    const d = document.createElement('div'); d.className = 'gp-snap';
    const cs = document.createElement('canvas'); cs.width = 300; cs.height = 300;
    cs.setAttribute('role', 'img'); cs.setAttribute('aria-label', `Constellation ${sn.why === 'peak' ? 'at the best signal' : 'mid-pass'}`);
    const cap = document.createElement('span'); cap.textContent = passSnapCaption(sn, r);
    d.append(cs, cap); host.appendChild(d);
    const g = cs.getContext('2d');
    if (!g) continue;
    const S = cs.width;
    g.strokeStyle = dim; g.globalAlpha = 0.35; g.beginPath(); g.moveTo(S / 2, 0); g.lineTo(S / 2, S); g.moveTo(0, S / 2); g.lineTo(S, S / 2); g.stroke();
    g.globalAlpha = 0.6; g.setLineDash([3, 3]);
    for (const [tx, ty] of constTargets(r.clusters, S)) { g.beginPath(); g.arc(tx, ty, S * 0.07, 0, 2 * Math.PI); g.stroke(); }
    g.setLineDash([]); g.globalAlpha = 0.75; g.fillStyle = pt;
    const px = constPixels(sn.pts, r.scale, S);
    for (let i = 0; i < px.length; i += 2) g.fillRect(px[i] - 1.5, px[i + 1] - 1.5, 3, 3);
    g.globalAlpha = 1;
  }
}
let seq = 0;
/** The viewer opened `it`: its record (if it names one) fetched and drawn; nothing at all for an item without one. */
export function passRecordSetup(it: { hl?: unknown }, fetchText: (name: string) => Promise<string | null>) {
  const el = passRecordEl();
  const my = ++seq;
  el.hidden = true; el.innerHTML = '';
  const name = passRecordOfItem(it);
  if (!name) return;
  void fetchText(name).then((t) => {
    if (my !== seq || !t) return;
    const r = parsePassRecord(t);
    if (!r) return;
    el.hidden = false;
    drawPassRecord(el, r);
  }).catch(() => {});
}
/** BACK / another item: the block goes. */
export function passRecordHide() { seq++; const el = document.getElementById('galPass'); if (el) { el.hidden = true; el.innerHTML = ''; } }
