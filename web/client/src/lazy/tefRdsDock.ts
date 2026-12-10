/**
 * lazy/tefRdsDock.ts — ★★ 12-10 (Stuart) THE RDS SIDE CARD for a SHORT, WIDE window (a phone on its side, a desktop browser made
 * tiny). There the details panel could not sit under the dial — scrolling down to it put every touch on the dial, which RETUNED.
 * The dial keeps centre stage; the RDS block lives in the edge dock the server-health pill and the map's chips use (healthTuck),
 * its tab wearing the RDS mark. Open, it slides over the dial; › or a flick tucks it back. Tucked by default.
 * Its own chunk: only a short, wide TEF screen fetches it (tefUi.ts placeRds) — the first visit carries none of it.
 */
/* ★ the edge dock's LOOK (index.html .edgeDock) with its own tiny out/tucked switch — importing healthTuck here split it out of
 *  the main bundle into a chunk of its own, +1.6 KB on every first visit. Tab or a swipe in → out; › or a swipe out → tucked. */
function set(d: HTMLElement, out: boolean): void {
  d.classList.toggle('tucked', !out);
  d.querySelector<HTMLElement>('.hCard')!.inert = !out;
  d.querySelector<HTMLElement>('.hTab')!.inert = out;
}
function swipe(e: HTMLElement, f: (dx: number) => void): void {
  let x0 = NaN;
  e.addEventListener('pointerdown', (ev) => { x0 = ev.clientX; });
  e.addEventListener('pointerup', (ev) => { if (x0 === x0) f(ev.clientX - x0); x0 = NaN; });
}

const STYLE = `#tefView .tefRdsDock{position:absolute;top:8px;right:0;bottom:8px;width:min(94%,820px);z-index:6}
#tefView .tefRdsDock .hCard{height:100%;box-sizing:border-box;background:rgba(8,6,1,.95);cursor:default}
#tefView .tefRdsDock .hBody{flex:1;min-width:0;display:flex;padding:4px 0}
#tefView .tefRdsDock .tefRdsSec{height:auto;flex:1;min-height:0}
#tefView .tefRdsDock .tefLogo{height:auto;max-height:100%;width:clamp(110px,20vw,200px)}
#tefView .tefRdsDock .hTab{top:calc(50% - 30px);height:60px;width:calc(50px + env(safe-area-inset-right,0px))}
#tefView .tefRdsDock .hTab img{width:38px;background:#fff;padding:1px 2px;border-radius:2px}`;

let dockEl: HTMLElement | null = null;

/** Put the RDS block (`sec`) in the side card inside the TEF view (`root`) — built once, tucked to start with. */
export function dock(root: HTMLElement, sec: HTMLElement): void {
  if (!document.getElementById('tefDockStyle')) {
    const s = document.createElement('style'); s.id = 'tefDockStyle'; s.textContent = STYLE; document.head.appendChild(s);
  }
  if (!dockEl) {
    const d = document.createElement('div'); d.className = 'edgeDock tefRdsDock';
    d.dataset.gpskip = '';
    d.innerHTML = '<div class="hCard"><button type="button" class="hTuck" aria-label="Hide the RDS details" title="Tuck away">›</button>'
      + '<div class="hBody"></div></div><button type="button" class="hTab" aria-label="Show the RDS details" title="RDS details">'
      + '<img alt="RDS"><span class="hTabChev" aria-hidden="true">‹</span></button>';
    d.querySelector('img')!.src = (document.getElementById('vtsRds') as HTMLImageElement | null)?.src ?? '';
    const card = d.querySelector<HTMLElement>('.hCard')!, tab = d.querySelector<HTMLElement>('.hTab')!;
    d.querySelector<HTMLElement>('.hTuck')!.onclick = () => set(d, false);
    tab.onclick = () => set(d, true);
    swipe(card, (dx) => { if (dx > 50) set(d, false); });
    swipe(tab, (dx) => { if (dx < -20) set(d, true); });
    set(d, false);
    dockEl = d;
  }
  if (dockEl.parentElement !== root) { set(dockEl, false); root.append(dockEl); }
  const body = dockEl.querySelector<HTMLElement>('.hBody')!;
  if (sec.parentElement !== body) body.append(sec);
}

/** A taller window again: the block goes back under the dial, the card away. */
export function undock(root: HTMLElement, sec: HTMLElement): void {
  dockEl?.remove();
  if (sec.parentElement !== root) root.append(sec);
}
