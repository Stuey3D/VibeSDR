/**
 * lazy/tefRdsDock.ts — ★★ 12-10 (Stuart) THE RDS SIDE CARD for a SHORT, WIDE window (a phone on its side, a desktop browser made
 * tiny). There the details panel could not sit under the dial — scrolling down to it put every touch on the dial, which RETUNED.
 * The dial keeps centre stage; the RDS block lives in the edge dock the server-health pill and the map's chips use (healthTuck),
 * its tab wearing the RDS mark — on the LEFT edge, at the BOTTOM (Stuart 12-10: off the station names at the dial's top right). Open, it slides over the dial; › or a flick tucks it back. Tucked by default.
 * Its own chunk: only a short, wide TEF screen fetches it (tefUi.ts placeRds) — the first visit carries none of it.
 */
/* ★ the edge dock's LOOK (index.html .edgeDock) with its own tiny out/tucked switch — importing healthTuck here split it out of
 *  the main bundle into a chunk of its own, +1.6 KB on every first visit. Tab or a swipe in → out; › or a swipe out → tucked. */
function set(d: HTMLElement, out: boolean): void {
  d.classList.toggle('tucked', !out);
  // ★ :scope > — the lent health pill is an edge dock too, with its own .hCard/.hTab nested inside this card
  d.querySelector<HTMLElement>(':scope>.hCard')!.inert = !out;
  d.querySelector<HTMLElement>(':scope>.hTab')!.inert = out;
}
function swipe(e: HTMLElement, f: (dx: number) => void): void {
  let x0 = NaN;
  e.addEventListener('pointerdown', (ev) => { x0 = ev.clientX; });
  e.addEventListener('pointerup', (ev) => { if (x0 === x0) f(ev.clientX - x0); x0 = NaN; });
}

const STYLE = `#tefView .tefRdsDock{position:absolute;top:8px;left:0;bottom:8px;width:min(94%,820px);z-index:6}
#tefView .tefRdsDock .hCard{height:100%;box-sizing:border-box;background:rgba(8,6,1,.95);cursor:default}
#tefView .tefRdsDock .hBody{flex:1;min-width:0;display:flex;padding:4px 0}
#tefView .tefRdsDock .tefRdsSec{height:auto;flex:1;min-height:0}
#tefView .tefRdsDock .tefLogo{height:auto;max-height:100%;width:clamp(110px,20vw,200px)}
#tefView .tefRdsDock .tefRdsSec .tefSide{align-self:stretch;display:flex;flex-direction:column;gap:4px;min-height:0;max-height:100%;width:clamp(110px,22vw,200px);flex:none}
#tefView .tefRdsDock .tefRdsSec .tefSide img.tefLogo{flex:0 1 auto;min-height:0;height:auto;max-height:40%;width:100%;margin-top:0}
#tefView .tefRdsDock .tefRdsSec .tefSide .tefProgBox{flex:1 1 0;min-height:0;display:flex}
#tefView .tefRdsDock .tefRdsSec .tefSide img.tefProg{width:100%;height:100%;max-height:none;object-fit:contain}
#tefView .tefRdsDock .hTab{top:auto;bottom:0;height:60px;width:calc(50px + env(safe-area-inset-left,0px))}
#tefView .tefRdsDock .hTab img{width:38px;background:#fff;padding:1px 2px;border-radius:2px}
#tefView .tefRdsSec{position:relative}
#tefView .tefSrv{position:absolute;left:0;bottom:0;z-index:6;width:max-content;box-sizing:border-box;padding:4px 8px;
  border:1px solid var(--bar-border);border-radius:6px;background:rgba(8,6,1,.9);font:11px ui-monospace,monospace;color:var(--text-dim)}
#tefView .tefRdsSec>.tefRds{padding-bottom:64px}
@media (max-width:640px){#tefView .tefSrv{left:auto;right:0}#tefView .tefRdsSec>.tefRds{padding-bottom:0}}
#tefView .tefSrvDock{position:absolute;right:0;bottom:8px;z-index:6}
#tefView .tefSrvDock .tefSrv{position:static;border:0;background:none;width:auto}
#tefView .tefSrvDock .hTab{top:auto;bottom:0}
#tefView .tefSrv #srvHealth{position:static}
#tefView .tefSrv #srvHealth .hCard{transform:none;pointer-events:auto;border:0;background:none;padding:2px 0 0}
#tefView .tefSrv #srvHealth .hTuck,#tefView .tefSrv #srvHealth .hTab{display:none}
#tefView .tefSrv #rxTimeLeft{color:var(--btn-text);margin-top:4px;font-size:13px}`;

let dockEl: HTMLElement | null = null;

/** Lay the TEF screen's cards out for this window: `short` = the RDS block in the side card and the server box bottom
 *  right over the dial; otherwise the block under the dial with the server box in its dead space. */
export function place(root: HTMLElement, sec: HTMLElement, short: boolean): void {
  if (!document.getElementById('tefDockStyle')) {
    const s = document.createElement('style'); s.id = 'tefDockStyle'; s.textContent = STYLE; document.head.appendChild(s);
  }
  if (short) dock(root, sec); else undock(root, sec);
  serverBox();
  // ★ 12-10 (Stuart: "in a popout card") a short window: the SERVER box is a card on the bottom-right edge, opposite RDS
  if (short) into(srvDock ||= makeDock('tefSrvDock', false, 'server health', '<span class="hTabPlus" aria-hidden="true">+</span>'), root, srvBox!);
  else { srvDock?.remove(); if (srvBox!.parentElement !== sec) sec.append(srvBox!); }
}

/** An edge dock (index.html .edgeDock look): `left` or the right edge, its card holding `body`'s contents, tucked to start. */
function makeDock(cls: string, left: boolean, label: string, tab: string): HTMLElement {
  const d = document.createElement('div'); d.className = `edgeDock ${left ? 'left ' : ''}${cls}`;
  d.dataset.gpskip = '';
  const out = left ? '\u2039' : '\u203a', back = left ? '\u203a' : '\u2039';
  d.innerHTML = `<div class="hCard"><button type="button" class="hTuck" aria-label="Hide the ${label}" title="Tuck away">${out}</button>`
    + `<div class="hBody"></div></div><button type="button" class="hTab" aria-label="Show the ${label}" title="${label}">`
    + `${tab}<span class="hTabChev" aria-hidden="true">${back}</span></button>`;
  const card = d.querySelector<HTMLElement>(':scope>.hCard')!, t = d.querySelector<HTMLElement>(':scope>.hTab')!, sg = left ? -1 : 1;
  d.querySelector<HTMLElement>('.hTuck')!.onclick = () => set(d, false);
  t.onclick = () => set(d, true);
  swipe(card, (dx) => { if (dx * sg > 50) set(d, false); });
  swipe(t, (dx) => { if (dx * sg < -20) set(d, true); });
  set(d, false);
  return d;
}
function into(d: HTMLElement, root: HTMLElement, e: HTMLElement): void {
  if (d.parentElement !== root) { set(d, false); root.append(d); }
  const body = d.querySelector<HTMLElement>(':scope>.hCard>.hBody')!;
  if (e.parentElement !== body) body.append(e);
}

/** Put the RDS block (`sec`) in the side card inside the TEF view (`root`). */
function dock(root: HTMLElement, sec: HTMLElement): void {
  dockEl ||= makeDock('tefRdsDock', true, 'RDS details',
    `<img alt="RDS" src="${(document.getElementById('vtsRds') as HTMLImageElement | null)?.src ?? ''}">`);
  into(dockEl, root, sec);
}

/** A taller window again: the block goes back under the dial, the card away. */
function undock(root: HTMLElement, sec: HTMLElement): void {
  dockEl?.remove();
  if (sec.parentElement !== root) root.append(sec);
}

/* ★★ 12-10 THE SERVER BOX — the page's own health pill (#srvHealth, which main.ts redraws) and guaranteed-time line
 *  (#rxTimeLeft) LENT into a small box sized to what it holds (just the chips with no time limit) — desktop: bottom LEFT
 *  of the RDS block, under the rows (Stuart 12-10: the right covered the RadioDNS picture); phone portrait: under the art; they go home on release(). A pill drawn after the box exists (the
 *  first health message, or back from a map that borrowed it) lands on <body>: the observer lends it again. */
let srvBox: HTMLElement | null = null, srvDock: HTMLElement | null = null, obs: MutationObserver | null = null;
const home = new Map<HTMLElement, { p: Node | null; n: Node | null }>();
function lend(e: HTMLElement | null): void {
  if (!e || !srvBox || e.parentElement === srvBox) return;
  if (!home.has(e)) home.set(e, { p: e.parentNode, n: e.nextSibling });
  e.classList.remove('tucked');
  srvBox.append(e);
}
function lendAll(): void { lend(document.getElementById('srvHealth')); lend(document.getElementById('rxTimeLeft')); }
function serverBox(): void {
  if (!srvBox) {
    srvBox = document.createElement('div'); srvBox.className = 'tefSrv';
        obs = new MutationObserver(lendAll); obs.observe(document.body, { childList: true });
  }
  lendAll();
}
/** The TEF screen is going: everything lent goes home, the box and the side card away. */
export function release(): void {
  obs?.disconnect(); obs = null;
  for (const [e, h] of home) if (h.p) (h.p as Element).insertBefore(e, h.n && h.n.parentNode === h.p ? h.n : null);
  home.clear(); srvBox?.remove(); srvBox = null; srvDock?.remove(); dockEl?.remove();
}
