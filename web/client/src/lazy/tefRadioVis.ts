/**
 * lazy/tefRadioVis.ts — RadioDNS PROGRAMME INFO in the TEF screen's Advanced RDS box (12-08, Stuart: experimental).
 *
 * The server follows the tuned station's RadioVIS feed (vibeserver/radiovis.h) and adds what it says to the `tefRds`
 * message as `"prog":{"img":"https://…","text":"…","src":"RadioVIS"}` — only while there is something. Here:
 *   • the TEXT as a wide row ("NOW · RadioDNS") under RADIOTEXT / RT+, in the box's own grid and styling;
 *   • the IMAGE under the station logo, in the logo's column;
 *   • nothing at all when there is no data — the box then looks exactly as before.
 *
 * ★★ IN THE TEF-ONLY CHUNK, NOT tefUi.ts: the first visit's budget is full (scripts/build-web.mjs). It reaches the page
 *    through the call main.ts already makes on every tefRds (tefDialLazy tefLearnSeen), so the first visit carries not one
 *    byte of it. tefUi redraws its grid several times a second (renderRds), so the row is put back after each redraw by a
 *    MutationObserver on the grid — childList only, and a no-op when the row is already in place.
 * ★★ ONLY FOR THE STATION ON SCREEN: shown while the box's PI row shows the PI the data came with. A retune empties the
 *    PI row at once (the server's empty message follows), so the last station's picture never sits under the next one.
 * ★ The image: decoded off the main thread, no referrer (the broadcaster's CDN need not learn this server's address),
 *   swapped only when the URL changes, the old one released, hidden on an error. http → https for the hosts measured to
 *   serve it (an https page would block plain http). ★ Should an on-air picture ever exist (FM has none), it wins — this
 *   draws into its own slot only.
 */

import { scrollLong } from './tefMarquee';
/** ★★ 12-10 (Stuart: "only the radiotext scrolls and not the radiodns info") — tefUi starts the phone ticker right after its
 *  redraw, BEFORE this row is put back (the observer runs after), so the row only ever got the ellipsis. It runs the
 *  same ticker on itself once it is in place — the radiotext's pace and phasing (tefMarquee). */
const phone = typeof matchMedia === 'function' ? matchMedia('(max-width:640px)') : null;
const mk = (tag: 'span', cls: string, text?: string): HTMLElement => { const e = document.createElement(tag); e.className = cls; if (text) e.textContent = text; return e; };

interface Prog { pi: number; img: string; text: string }

/** Hosts measured (2026-12-08) to serve the same image over https: the BBC's RadioVIS CDN and Global's slideshow host. */
const HTTPS_OK = /(^|\.)(bbci\.co\.uk|bbc\.co\.uk|musicradio\.com)$/i;
export function tefProgUrl(u: string): string {
  const m = /^http:\/\/([^/:?#]+)(.*)$/i.exec(u);
  return m && HTTPS_OK.test(m[1]) ? 'https://' + m[1] + m[2] : u;
}

let want: Prog | null = null;
let grid: Element | null = null;
let obs: MutationObserver | null = null;
let row: HTMLElement | null = null, rowV: HTMLElement | null = null;
let side: HTMLElement | null = null, img: HTMLImageElement | null = null, imgUrl = '';

const STYLE = `#tefView .tefSide{display:flex;flex-direction:column;align-items:center;gap:8px;flex:none;width:clamp(180px,20vw,320px);align-self:stretch;min-height:0}
#tefView .tefSide>*{flex:0 1 auto;min-height:0}
#tefView .tefProgBox{display:flex}
#tefView .tefSide img.tefProg{max-height:100%}
#tefView .tefProg{display:block;width:clamp(180px,20vw,320px);height:auto;max-height:clamp(135px,15vw,240px);object-fit:contain;border-radius:6px;transition:transform .7s cubic-bezier(.2,.7,.2,1),opacity .7s ease-out}
#tefView .tefProgBox{overflow:hidden;border-radius:6px;flex:none}
#tefView .tefProgBox:has(>.tefProg[hidden]){display:none}
#tefView .tefProg.out{transform:translateY(105%);opacity:0;transition:transform .7s cubic-bezier(.6,0,.8,.3),opacity .7s ease-in}
#tefView .tefProg.now{transition:none}
#tefView .tefRds .tefProgSrc{opacity:.7}`;

/** Each `tefRds` message (main.ts → tefDialLazy tefLearnSeen). */
export function tefProgSeen(m: unknown): void {
  const r = m as { pi?: unknown; prog?: { img?: unknown; text?: unknown } } | null;
  const p = r?.prog, pi = Number(r?.pi);
  want = p && Number.isFinite(pi) && pi >= 0 ? { pi, img: String(p.img ?? ''), text: String(p.text ?? '') } : null;
  if (!want && !grid) return;   // never shown: nothing to undo
  attach();
  place();
}

function attach(): void {
  const view = document.getElementById('tefView');
  const g = view?.querySelector('.tefRds') ?? null;
  if (g !== grid) {   // ★ the TEF view is rebuilt when the radio changes: follow the new grid
    obs?.disconnect(); obs = null; grid = g; side = null;
    if (g) { obs = new MutationObserver(place); obs.observe(g, { childList: true }); }
  }
  if (!view || !g || (side && side.isConnected)) return;
  if (!document.getElementById('tefProgStyle')) {
    const s = document.createElement('style'); s.id = 'tefProgStyle'; s.textContent = STYLE; document.head.appendChild(s);
  }
  // the logo's column: the logo stays where it was, the programme image goes under it
  const sec = g.parentElement, logo = sec?.querySelector('img.tefLogo');
  if (!sec || !logo) return;
  side = document.createElement('div'); side.className = 'tefSide';
  logo.replaceWith(side);
  side.append(logo);
  if (!img) {
    img = document.createElement('img'); img.className = 'tefProg'; img.alt = ''; img.hidden = true;
    img.decoding = 'async'; img.referrerPolicy = 'no-referrer'; img.title = 'Programme image · RadioDNS';
    const me = img;
    me.onload = () => { me.hidden = !imgUrl; };
    me.onerror = () => { me.hidden = true; };
  }
  // ★ 12-09 the image sits in a clipped box: it drops OUT of the bottom and the next slides UP into it (swap, below)
  const box = document.createElement('div'); box.className = 'tefProgBox'; box.append(img);
  side.append(box);
  imgUrl = '';   // a new slot: load it again
}

/** The data, if it is for the station the box shows (its PI). */
function current(): Prog | null {
  if (!want || !grid) return null;
  // ★★ 12-12 the PI is the header row's (tefDialLazy tefRdsHead), no longer a grid cell
  const v = grid.querySelector('.tefPi')?.textContent ?? '';
  return v.startsWith(want.pi.toString(16).toUpperCase().padStart(4, '0')) ? want : null;
}

function place(): void {
  if (!grid) return;
  const cur = current();
  // ── the NOW row ──
  let after: Element | undefined, same = false;
  // ★ 12-08 (Stuart's Heart screenshot): Global's VIS text IS its radiotext — word for word, the row only repeats it. Hidden
  //   whenever it matches the RADIOTEXT or RT+ line (case and spacing aside); it comes back when they differ.
  const norm = (t: string | null | undefined) => (t ?? '').replace(/\s+/g, ' ').trim().toLowerCase();
  for (const d of grid.children) {
    const k = d.firstElementChild?.textContent;
    if (cur?.text && (k === 'RADIOTEXT' || k === 'RT+ · NOW PLAYING')) same = same || norm(d.lastElementChild?.textContent) === norm(cur.text);
    if (k === 'RT+ · NOW PLAYING') { after = d; break; }
    if (k === 'RADIOTEXT') after = d;
  }
  // ★★ 12-08 (Stuart: "the radio DNS line appearing makes everything shift … hide it when it's not showing anything but
  //    reserve the space") — on FM the row is always there under the radiotext; with nothing to add (no text, or the same
  //    as the radiotext) it is INVISIBLE, its line kept, so the text arriving or going moves nothing below it
  const show = !!cur?.text && !same;
  if (!after) row?.remove();
  else {
    if (!row) {
      row = document.createElement('div'); row.className = 'wide np';
      const k = document.createElement('span'); k.className = 'k'; k.append('NOW · ');
      const src = document.createElement('span'); src.className = 'tefProgSrc'; src.textContent = 'RadioDNS'; k.append(src);
      rowV = document.createElement('span'); rowV.className = 'v';
      row.append(k, rowV);
    }
    const t = show ? cur!.text : '\u00a0';
    if (rowV && rowV.dataset.t !== t) { rowV.dataset.t = t; rowV.textContent = t; rowV.style.textOverflow = ''; }   // ★ dataset: the ticker rewrites the text
    row.style.visibility = show ? '' : 'hidden';
    if (after.nextElementSibling !== row) after.after(row);   // ★ only a move re-triggers the observer, and then this is a no-op
    if (show && phone?.matches) scrollLong(grid as HTMLElement, mk);
    /* ★ 12-10 (Stuart: "a weird stuck bounce") not phone-width: plain text, as the radiotext row is. A ticker made while the
     *  window was narrow stayed in this KEPT row, re-inserted (restarted) on every RDS update — rocking in place, and wrapping */
    else if (rowV?.querySelector('.mq')) { rowV.textContent = t; rowV.style.textOverflow = ''; }
  }
  // ── the image ──
  if (!img) return;
  const u = cur?.img ? tefProgUrl(cur.img) : '';
  if (u === imgUrl) return;
  imgUrl = u;
  swap(u);
}

/* ★★ 12-09 (Stuart: "when the next image comes in the one already loaded drops down again and then the new one slides up.
 *  Station logo remains shrunk and doesn't move … in one slick transition") — the next picture is fetched FIRST, off-screen;
 *  only once it is in hand does the old one drop out and the new one rise in — ★ SLOW, .7 s each with a beat between
 *  (Stuart: "slow the slide off and slide on so it is a deliberate transition"): it falls away accelerating, rises in easing. The slot is never empty meanwhile, so
 *  the logo (sized by tefUi on "a programme image is showing") keeps its shrunk size throughout. No picture → the slot
 *  empties and the logo grows back, as before. */
let swapSeq = 0;
function swap(u: string): void {
  const me = img!, seq = ++swapSeq;
  if (!u) { me.hidden = true; me.classList.remove('out'); me.removeAttribute('src'); return; }   // ★ the old picture released
  const pre = new Image();
  pre.referrerPolicy = 'no-referrer'; pre.decoding = 'async';
  pre.onerror = () => { if (seq === swapSeq) { me.hidden = true; me.removeAttribute('src'); } };
  pre.onload = () => {
    if (seq !== swapSeq) return;
    const rise = () => {
      if (seq !== swapSeq) return;
      me.classList.add('now', 'out');   // parked below the box, no animation
      me.src = u; me.hidden = false;
      void me.offsetWidth;
      me.classList.remove('now');
      requestAnimationFrame(() => { if (seq === swapSeq) me.classList.remove('out'); });
    };
    if (me.hidden || !me.getAttribute('src')) rise();   // the first picture: it only rises
    else { me.classList.remove('now'); me.classList.add('out'); setTimeout(rise, 850); }
  };
  pre.src = u;
}
