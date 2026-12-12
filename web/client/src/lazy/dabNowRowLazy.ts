/**
 * lazy/dabNowRowLazy.ts — the DAB station list's TUNED row: larger (CSS `.dabSvc.on`) and, when there is programme info,
 * EXPANDING DOWN with it (Stuart 12-12). The rules — source order, flap protection — are src/services/dabNowRow.ts, the
 * same copy the app's DabPanel uses. Fetched the first time a DAB list is drawn (main.ts dabNowRowPaint), so a first visit
 * that never opens DAB carries none of it.
 */
import { DabRowFlap, dabChooseProg, dabProgSourceLabel, type DabProgInfo } from '../../../../src/services/dabNowRow';
import type { DabState } from '../spectrum';

const setText = (el: Element | null, t: string) => { if (el && el.textContent !== t) el.textContent = t; };
const setClass = (el: Element | null, c: string, on: boolean) => { if (el && el.classList.contains(c) !== on) el.classList.toggle(c, on); };
const setStyle = (el: HTMLElement | null, prop: string, v: string) => { if (el && el.style.getPropertyValue(prop) !== v) el.style.setProperty(prop, v); };

/**
 * ★★★ THE TUNED STATION'S ROW EXPANDS DOWN WITH ITS PROGRAMME (Stuart, 12-12; src/services/dabNowRow.ts has the rules,
 * shared with the app). The row is always larger while tuned (CSS `.dabSvc.on`); when programme info exists — the on-air
 * slideshow, then the multiplex's own schedule (SPI), then RadioVIS relayed by the server — a second part slides open
 * under the logo and RadioText: the programme image, and one more line of text that scrolls like the RadioText.
 *   ★★ FLAP-PROTECTED (DabRowFlap): opens after ~3 s of steady info, closes only after ~2 min without; a new picture or
 *      text replaces the old in place; a retune starts the new row closed.
 *   ★ The image: fetched only for the tuned station, decoded off the main thread, no referrer to a broadcaster's CDN,
 *     swapped only once the next one has loaded — the old slides out to the LEFT, the new comes in FROM the left (the TEF
 *     box's transition, turned on its side). prefers-reduced-motion: a crossfade (CSS).
 *   ★★★ NO innerHTML WITH ANY OF IT. The box's markup is a fixed string; the text goes in by textContent and the URL by
 *       .src (dabChooseProg has already refused anything that could break out of an attribute) — the dabLogoTag lesson.
 */
/* ★ The row's CSS comes with the chunk (a first visit that never opens DAB carries none of it). THE TUNED ROW IS LARGER
 *  (Stuart): a bigger logo, a bigger name, its RadioText easier to read — in line with the others, scrolling off like any
 *  row. Its programme part wraps onto a line of its own under the logo and RadioText, so the row wraps and the name column
 *  has no basis of its own (it would otherwise claim its whole scrolling label's width and push itself onto a new line).
 *  The part slides open (grid rows 0fr → 1fr); the old picture leaves moving right → left, the new comes in from the left;
 *  prefers-reduced-motion: no slide, a crossfade. */
const STYLE = `.dabSvc { flex-wrap: wrap; }
.dabSvc .nm { flex-basis: 0; min-width: 0; }
.dabSvc.on { padding: 9px 9px 9px 8px; }
.dabSvc.on .dabLogo { width:46px; height:46px; border-radius:6px; }
.dabSvc.on .nmT { font-size: 1.18em; font-weight: 600; letter-spacing: .2px; }
.dabSvc.on .dls { font-size: 11.5px; opacity: .85; margin-top: 2px; }
.dabProg { flex: 1 0 100%; display:grid; grid-template-rows: 0fr; transition: grid-template-rows .45s cubic-bezier(.2,.7,.2,1); }
.dabProg.open { grid-template-rows: 1fr; }
.dabProg.now { transition: none; }
.dabProgIn { overflow:hidden; min-height:0; min-width:0; }
/* 12-12 closed = not painted: Safari let the scrolling text (its own layer) paint a sliver past the 0fr clip, thin lines
   under the RadioText until the row opened (Stuart 12-12). Hidden once the close has finished sliding; shown at once. */
.dabProg:not(.open) .dabProgIn { visibility:hidden; transition: visibility 0s .45s; }
.dabProg.now:not(.open) .dabProgIn { transition: none; }
.dabProgPic { overflow:hidden; border-radius:6px; width: min(100%, 240px); margin: 8px 0 2px; }
.dabProgPic.none { display:none; }
.dabProgPic img { display:block; width:100%; height:auto; max-height:180px; object-fit:contain;
transition: transform .6s cubic-bezier(.2,.7,.2,1), opacity .6s ease-out; }
.dabProgPic img.out { transform: translateX(-105%); opacity: 0; transition: transform .6s cubic-bezier(.6,0,.8,.3), opacity .6s ease-in; }
.dabProgPic img.now { transition: none; }
.dabSvc.on .dabProgTx { display:flex; gap:6px; align-items:baseline; min-width:0; margin-top:5px; }
.dabSvc.on .dabProgTx .src { font-size:9px; letter-spacing:1px; opacity:.6; flex:0 0 auto; color: var(--unit); }
.dabSvc.on .dabProgTx .src:empty { display:none; }
.dabSvc.on .dabProgTx .dls { flex:1 1 auto; min-width:0; margin-top:0; font-size:11.5px; opacity:.9; }
@media (prefers-reduced-motion: reduce) {
.dabProg { transition: none; }
.dabProgPic img, .dabProgPic img.out { transform: none; transition: opacity .3s linear; }
}`;
function style(): void {
  if (document.getElementById('dabNowRowStyle')) return;
  const el = document.createElement('style'); el.id = 'dabNowRowStyle'; el.textContent = STYLE; document.head.appendChild(el);
}

const flap = new DabRowFlap();
/** A new multiplex: the tuned row starts closed. */
export function resetNowRow(): void { flap.reset(); }
let dabRowWasOpen = false, dabRowImgUrl = '', dabRowSwapSeq = 0;
export function paintNowRow(st: HTMLElement, d: DabState, slideUrl: string, guideImgUrl: string): void {
  style();
  const cur = d.sid ? d.services.find(x => x.sid === d.sid) : undefined;
  let info: DabProgInfo | null = null;
  if (cur && d.locked) info = dabChooseProg({ slideUrl, guide: d.epgNow ?? null, guideImgUrl, vis: d.prog ?? null, dls: d.dls });
  const view = flap.step(performance.now(), cur ? `${d.eid}|${cur.sid}` : '', info);
  // only the tuned row ever carries the part — a retune takes it off the old row at once
  for (const el of Array.from(st.querySelectorAll('.dabProg')) as HTMLElement[])
    if (!cur || (el.parentElement as HTMLElement | null)?.dataset.sid !== String(cur.sid)) { el.remove(); dabRowImgUrl = ''; }
  const row = cur ? st.querySelector(`.dabSvc[data-sid="${cur.sid}"]`) as HTMLElement | null : null;
  const wasOpen = dabRowWasOpen;
  dabRowWasOpen = view.open;
  if (!row) return;
  let box = row.querySelector(':scope > .dabProg') as HTMLElement | null;
  if (!box) {
    if (!view.open) return;
    box = document.createElement('div');
    box.className = 'dabProg';
    box.innerHTML = '<div class="dabProgIn"><div class="dabProgPic none"><img alt="" decoding="async" referrerpolicy="no-referrer"></div>'
      + '<div class="dabProgTx"><span class="src"></span><span class="dls"><span class="dlsIn"></span></span></div></div>';   // fixed markup, no data
    row.appendChild(box);
    dabRowImgUrl = '';
    if (wasOpen) box.classList.add('open', 'now');   // the list was rebuilt under an open row: it is open, not opening
    void box.offsetHeight;
    box.classList.remove('now');
  }
  setClass(box, 'open', view.open);
  if (!view.open) return;   // closing: the last picture and text slide away with the part, then go with the next retune
  const shown = view.shown!;
  // ── the text ──
  const src = box.querySelector('.src') as HTMLElement, inner = box.querySelector('.dlsIn') as HTMLElement;
  setText(src, shown.text ? dabProgSourceLabel(shown.textSrc) : '');
  if (inner.textContent !== shown.text) { inner.textContent = shown.text; delete inner.dataset.armed; inner.classList.remove('scroll'); }
  setStyle(box.querySelector('.dabProgTx') as HTMLElement, 'display', shown.text ? '' : 'none');
  // ── the picture ──
  if (shown.img !== dabRowImgUrl) { dabRowImgUrl = shown.img; dabRowSwap(box, shown.img); }
}
function dabRowSwap(box: HTMLElement, u: string) {
  const pic = box.querySelector('.dabProgPic') as HTMLElement, me = pic.querySelector('img') as HTMLImageElement;
  const seq = ++dabRowSwapSeq;
  if (!u) { pic.classList.add('none'); me.removeAttribute('src'); return; }   // ★ the old picture released
  const pre = new Image();
  pre.referrerPolicy = 'no-referrer'; pre.decoding = 'async';
  pre.onload = () => {
    if (seq !== dabRowSwapSeq || !me.isConnected) return;
    const enter = () => {
      if (seq !== dabRowSwapSeq) return;
      me.classList.add('now', 'out');   // parked off to the LEFT, no animation
      me.src = u; pic.classList.remove('none');
      void me.offsetWidth;
      me.classList.remove('now');
      requestAnimationFrame(() => { if (seq === dabRowSwapSeq) me.classList.remove('out'); });   // in, moving left → right
    };
    if (pic.classList.contains('none') || !me.getAttribute('src')) enter();   // the first picture only comes in
    else { me.classList.remove('now'); me.classList.add('out'); setTimeout(enter, 650); }   // the old exits right → left first
  };
  pre.onerror = () => { if (seq === dabRowSwapSeq && !me.getAttribute('src')) pic.classList.add('none'); };   // keep the last good one
  pre.src = u;
}
