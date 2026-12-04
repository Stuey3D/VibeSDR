/**
 * galleryLive.ts — ★★ b101 LIVE NOW in the web gallery (Stuart, 2026-12-04): a row at the top of the gallery's first page
 * listing everything being received right now, and TAP TO WATCH IT — a WEFAX chart drawing line by line, an SSTV picture
 * filling in, NAVTEX text arriving — with the status / SNR strip and the "Auto Interference Removal" strip. When it is saved
 * the live view becomes the saved item in place (the picture is fetched first, then swapped — no blank, no reload).
 *  ★ Part of the gallery's own chunk (galleryPanel.ts imports it): fetched the first time the gallery opens, never on a first
 *    visit. The rules are src/utils/galleryLive.ts (shared with the app); the server is vibe_gallery_live.h.
 *  ★★★ NO TIGHT POLLING: the list is read when page 1 draws, then at most every 45 s while the gallery is open and visible
 *    (backing off on failure). One socket per open item, closed when the item closes or the tab hides, reopened when shown.
 *  ★ Gallery reads go direct (galUrl → dataUrl: the free tunnel, never the directory's Worker).
 */
import { applyLiveText, liveCleanupWords, liveHeading, liveListDelay, liveReconnectDelay, liveRowLine, liveSocketPath, liveStatusWords,
         liveWatchingLine, parseLiveList, parseLiveMsg, parseLiveStrip, savedItemOf, toWs, LIVE_ENDED_WORDS, LIVE_FULL_WORDS, LIVE_GONE_WORDS,
         LIVE_LOST_WORDS, type LiveList, type LiveRow } from '../../../src/utils/galleryLive';

export interface LiveHost {
  /** readAuthUrl(P(path)) — this page's own route to the server, with the read proof */
  galUrl(path: string): string;
  /** BASE_PATH ('' or '/r/<id>') — swapped for an item's own route */
  basePath: string;
  /** hide the list and show #galView (the item view) */
  showView(): void;
  /** open a saved item as the gallery always does (galleryPanel openGalleryItem) */
  openSaved(it: { f: string; k: string; title: string; hz: number; t: number; o: string }): void;
  /** is the list (page 1) still what is showing? */
  listShowing(): boolean;
  /** ★★ (Stuart 12-04) an item left LIVE NOW (saved or dropped): reload page 1, so a saved one is in the list now — not
   *  only after leaving the gallery and coming back */
  listChanged(): void;
}
let H: LiveHost;
export function bindLive(h: LiveHost): void { H = h; }

const $ = (id: string) => document.getElementById(id) as HTMLElement;
let cssDone = false;
function css(): void {
  if (cssDone) return;
  cssDone = true;
  const st = document.createElement('style');
  st.textContent = `
.galLiveHead{display:flex;align-items:center;gap:8px;margin:2px 0 4px;font-weight:700;letter-spacing:.06em;font-size:12px;color:var(--amber,#f5a623)}
.galLiveHead .dot{width:8px;height:8px;border-radius:50%;background:#e33;box-shadow:0 0 6px #e33;animation:galLiveBlink 1.6s infinite}
@keyframes galLiveBlink{50%{opacity:.35}}
@media (prefers-reduced-motion: reduce){.galLiveHead .dot{animation:none}}
.galLiveHead .own{font-weight:400;letter-spacing:0;opacity:.75}
.sres.galLiveRow{border-left:3px solid #e33}
.sres.galLiveRow .f{color:#e33}
#galLive{margin-top:6px}
#galLive .galLiveStrip{font-size:12px;padding:4px 8px;border-radius:6px;margin:4px 0;background:rgba(127,127,127,.12)}
#galLive .galLiveClean{background:rgba(40,160,80,.15)}
#galLive .galLiveClean.idle{background:rgba(127,127,127,.12)}
#galLive .galLiveNote{font-size:12px;opacity:.85;margin:6px 0}
#galLiveScroll{max-height:60vh;overflow:auto;border-radius:6px;background:#fff}
#galLiveCanvas{display:block;width:100%;height:auto;image-rendering:auto}
#galLiveText{white-space:pre-wrap;word-break:break-word;max-height:55vh;overflow-y:auto;margin:0}
`;
  document.head.appendChild(st);
}

// ── THE LIST ─────────────────────────────────────────────────────────────────────────────────────────────────────────
let listTimer: ReturnType<typeof setTimeout> | null = null;
let listFails = 0;
let listSeq = 0;
let lastList: LiveList | null = null;

/** The LIVE NOW section's own box, just above #galList — the list's other standing rows (sky plot, NAVTEX map…) are
 *  inserted at the list's top as their reads come back, so LIVE NOW stays first whatever order they land in. */
export function liveListEl(): HTMLElement {
  let el = document.getElementById('galLiveList');
  if (!el) {
    el = document.createElement('div'); el.id = 'galLiveList'; el.hidden = true;
    $('galList').parentElement!.insertBefore(el, $('galList'));
  }
  return el;
}
/** Draw (or redraw) the LIVE NOW section (page 1 of the list). The caller has seen "live":true. */
export async function liveRowsInsert(onOpen: (r: LiveRow) => void): Promise<void> {
  const host = liveListEl();
  css();
  const seq = ++listSeq;
  if (listTimer) { clearTimeout(listTimer); listTimer = null; }
  let list: LiveList | null = null;
  try {
    const r = await fetch(H.galUrl('/vibeserver/gallery/live.json'), { cache: 'no-store' });
    list = r.ok ? parseLiveList(await r.json()) : null;
    listFails = r.ok ? 0 : listFails + 1;
  } catch { listFails++; }
  if (seq !== listSeq) return;
  const before = lastList;
  lastList = list;
  // ★★ one that was live and is not now has finished: the saved list below reloads (it calls back here; nothing is gone then)
  if (before && list && H.listShowing() && before.items.some((b) => !list!.items.some((x) => x.id === b.id))) { H.listChanged(); return; }
  host.innerHTML = '';
  host.hidden = !(list && list.items.length && H.listShowing());
  if (list && list.items.length && H.listShowing()) {
    const head = document.createElement('div'); head.className = 'galLiveHead';
    const dot = document.createElement('span'); dot.className = 'dot'; dot.setAttribute('aria-hidden', 'true');
    head.appendChild(dot); head.appendChild(document.createTextNode(liveHeading(list.items.length)));
    const own = liveWatchingLine(list);   // ★ the owner only (the server sends "watching" to the admin alone)
    if (own) { const o = document.createElement('span'); o.className = 'own'; o.textContent = `· ${own}`; head.appendChild(o); }
    const frag = document.createDocumentFragment();
    frag.appendChild(head);
    for (const it of list.items) {
      const row = document.createElement('div'); row.className = 'sres galLiveRow'; row.tabIndex = 0; row.setAttribute('role', 'button');
      const f = document.createElement('span'); f.className = 'f'; f.textContent = 'LIVE';
      const n = document.createElement('span'); n.className = 'n';
      n.appendChild(document.createTextNode(it.title || it.kind.toUpperCase()));
      n.appendChild(document.createElement('br'));
      const src = document.createElement('span'); src.className = 'src'; src.textContent = liveRowLine(it);
      n.appendChild(src);
      const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.textContent = 'WATCH';
      mb.title = 'Watch it being received'; mb.setAttribute('aria-label', `Watch live: ${it.title}`);
      const go = () => onOpen(it);
      mb.onclick = (e) => { e.stopPropagation(); go(); };
      mb.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') e.stopPropagation(); };
      row.onclick = go;
      row.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); go(); } };
      row.appendChild(f); row.appendChild(n); row.appendChild(mb);
      frag.appendChild(row);
    }
    host.appendChild(frag);
  }
  // ★ again in 45 s (doubling on failures, to 10 min) — only while the list is showing and the page is visible
  listTimer = setTimeout(() => {
    listTimer = null;
    if (seq !== listSeq || !H.listShowing()) return;
    if (document.hidden) { document.addEventListener('visibilitychange', function once() { if (!document.hidden) { document.removeEventListener('visibilitychange', once); if (seq === listSeq && H.listShowing()) void liveRowsInsert(onOpen); } }); return; }
    void liveRowsInsert(onOpen);
  }, liveListDelay(listFails));
}
/** The gallery closed, the page changed, a filter left page 1: no more list reads. */
export function liveListStop(): void {
  listSeq++; if (listTimer) { clearTimeout(listTimer); listTimer = null; }
  const el = document.getElementById('galLiveList'); if (el) { el.hidden = true; el.innerHTML = ''; }
}
/** The list hidden under an open item (kept, shown again with BACK). */
export function liveListShow(on: boolean): void { const el = document.getElementById('galLiveList'); if (el && el.childElementCount) el.hidden = !on; }
/** The last list (tests, the pad). */
export function liveListNow(): LiveList | null { return lastList; }

// ── THE VIEWER ───────────────────────────────────────────────────────────────────────────────────────────────────────
interface ViewState {
  row: LiveRow;
  ws: WebSocket | null;
  hello: Extract<ReturnType<typeof parseLiveMsg>, { t: 'hello' }> | null;
  text: string;
  draw: Promise<void>;
  rowsDrawn: number;
  attempt: number;
  retry: ReturnType<typeof setTimeout> | null;
  finished: boolean;
  follow: boolean;
}
let V: ViewState | null = null;
let panelWatch: MutationObserver | null = null;   // ★ the panel closing (any way: CLOSE, back, Escape, a click away) closes the socket

function liveEl(): HTMLElement {
  let el = document.getElementById('galLive');
  if (!el) {
    el = document.createElement('div'); el.id = 'galLive'; el.hidden = true;
    el.innerHTML = '<div class="galLiveStrip" id="galLiveStatus" role="status" aria-live="polite"></div>'
      + '<div class="galLiveStrip galLiveClean" id="galLiveClean" hidden></div>'
      + '<div class="galLiveNote" id="galLiveNote" hidden></div>'
      + '<div id="galLiveScroll" hidden><canvas id="galLiveCanvas" width="1" height="1"></canvas></div>'
      + '<pre id="galLiveText" hidden></pre>';
    $('galWrap').parentElement!.insertBefore(el, $('galWrap'));
  }
  return el;
}
function note(t: string): void { const n = $('galLiveNote'); n.textContent = t; n.hidden = !t; }

/** Open the live view of `row` (from the LIVE NOW list). */
export function openLive(row: LiveRow): void {
  css();
  liveClose();
  H.showView();
  const el = liveEl();
  el.hidden = false;
  for (const id of ['galText', 'galImg', 'galDl', 'galRot', 'galDlStrip', 'galOutline', 'galTr', 'galDel', 'galCap', 'galQual']) { const e = document.getElementById(id); if (e) e.hidden = true; }
  $('galViewMeta').textContent = `LIVE · ${row.title}`;
  $('galLiveStatus').textContent = row.progress || 'connecting…';
  $('galLiveClean').hidden = true;
  note('');
  const cv = $('galLiveCanvas') as HTMLCanvasElement;
  cv.width = 1; cv.height = 1;
  $('galLiveScroll').hidden = true; $('galLiveText').hidden = true; $('galLiveText').textContent = '';
  V = { row, ws: null, hello: null, text: '', draw: Promise.resolve(), rowsDrawn: 0, attempt: 0, retry: null, finished: false, follow: true };
  const sc = $('galLiveScroll');
  sc.onscroll = () => { if (V) V.follow = sc.scrollTop + sc.clientHeight >= sc.scrollHeight - 24; };
  document.addEventListener('visibilitychange', onVis);
  const panel = document.getElementById('galleryPanel');
  if (panel && typeof MutationObserver === 'function') {
    panelWatch = new MutationObserver(() => { if (!panel.classList.contains('open')) { liveClose(); liveListStop(); } });
    panelWatch.observe(panel, { attributes: true, attributeFilter: ['class'] });
  }
  connect();
}
/** BACK, another item, the gallery closing: the socket closes and nothing is kept. */
export function liveClose(): void {
  document.removeEventListener('visibilitychange', onVis);
  if (panelWatch) { panelWatch.disconnect(); panelWatch = null; }
  if (V) {
    if (V.retry) clearTimeout(V.retry);
    try { V.ws?.close(); } catch { /* gone */ }
    V = null;
  }
  const el = document.getElementById('galLive');
  if (el) el.hidden = true;
  const dl = document.getElementById('galDl'); if (dl) dl.hidden = false;
}
export function liveOpen(): boolean { return !!V; }

function onVis(): void {
  if (!V || V.finished) return;
  if (document.hidden) { try { V.ws?.close(); } catch { /* gone */ } V.ws = null; if (V.retry) { clearTimeout(V.retry); V.retry = null; } }
  else if (!V.ws) connect();   // ★ shown again: a fresh snapshot (the server sends everything so far)
}

function socketUrl(row: LiveRow): string {
  // ★ this page's route with its read proof, the item's own radio route in place of ours (the item lives in that process)
  const plain = liveSocketPath({ id: row.id, via: '' });
  let u = H.galUrl(plain);
  if (row.via) u = u.replace(`${H.basePath}${plain.split('?')[0]}`, `${row.via}${plain.split('?')[0]}`);
  if (/^https?:\/\//i.test(u)) return toWs(u);
  return `${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}${u}`;
}

function connect(): void {
  const v = V;
  if (!v || v.finished || document.hidden) return;
  let ws: WebSocket;
  try { ws = new WebSocket(socketUrl(v.row)); } catch { scheduleRetry(); return; }
  ws.binaryType = 'arraybuffer';
  v.ws = ws;
  ws.onmessage = (e) => {
    if (V !== v || v.ws !== ws) return;
    if (typeof e.data !== 'string') { onStrip(v, e.data as ArrayBuffer); return; }
    const m = parseLiveMsg(e.data);
    if (!m) return;
    v.attempt = 0;
    switch (m.t) {
      case 'hello': onHello(v, m); break;
      case 'text': {
        v.text = applyLiveText(v.text, m);
        const pre = $('galLiveText'); pre.hidden = false;
        const atEnd = pre.scrollTop + pre.clientHeight >= pre.scrollHeight - 24;
        pre.textContent = v.text;
        if (atEnd) pre.scrollTop = pre.scrollHeight;
        break;
      }
      case 'status': {
        $('galLiveStatus').textContent = liveStatusWords(m, v.hello?.kind || v.row.kind) || ' ';
        const c = liveCleanupWords(m.cleanup);
        const ce = $('galLiveClean'); ce.textContent = c; ce.hidden = !c; ce.classList.toggle('idle', !m.cleanup?.active);
        break;
      }
      case 'done': v.finished = true; void becomeSaved(v, m); break;
      case 'ended': v.finished = true; note(LIVE_ENDED_WORDS); $('galLiveStatus').textContent = 'stopped'; break;
      case 'full': v.finished = true; note(LIVE_FULL_WORDS); $('galLiveStatus').textContent = 'live view full'; break;
      case 'gone': v.finished = true; note(LIVE_GONE_WORDS); $('galLiveStatus').textContent = 'no longer live'; break;
    }
  };
  ws.onclose = () => {
    if (V !== v || v.ws !== ws) return;
    v.ws = null;
    if (!v.finished && !document.hidden) { note(LIVE_LOST_WORDS); void retryOrGone(v); }
  };
  ws.onerror = () => { /* onclose follows */ };
}
/** ★★ (Stuart 12-04) a view that keeps failing to reconnect asks LIVE NOW whether its item is still being received; one
 *  that has finished (saved or dropped) stops retrying and says so — never "trying again…" for ever. */
async function retryOrGone(v: ViewState): Promise<void> {
  if (v.attempt >= 2) {
    try {
      const r = await fetch(H.galUrl('/vibeserver/gallery/live.json'), { cache: 'no-store' });
      const list = r.ok ? parseLiveList(await r.json()) : null;
      if (V !== v || v.finished) return;
      if (list && !list.items.some((x) => x.id === v.row.id)) {
        v.finished = true; note(LIVE_GONE_WORDS); $('galLiveStatus').textContent = 'no longer live'; return;
      }
    } catch { /* unknown: keep trying */ }
    if (V !== v) return;
  }
  scheduleRetry();
}
function scheduleRetry(): void {
  const v = V;
  if (!v || v.retry) return;
  v.retry = setTimeout(() => { if (V !== v) return; v.retry = null; v.attempt++; connect(); }, liveReconnectDelay(v.attempt));
}

function onHello(v: ViewState, m: NonNullable<ViewState['hello']>): void {
  v.hello = m;
  note('');
  $('galViewMeta').textContent = `LIVE · ${m.title}`;
  if (m.image) {
    const cv = $('galLiveCanvas') as HTMLCanvasElement;
    // ★ a fresh snapshot follows: start clean at the right size (SSTV knows its height; WEFAX grows as it draws)
    cv.width = Math.max(1, m.w);
    cv.height = Math.max(64, m.h || Math.max(256, m.rows));
    const ctx = cv.getContext('2d');
    if (ctx) { ctx.fillStyle = m.ch === 3 ? '#000' : '#fff'; ctx.fillRect(0, 0, cv.width, cv.height); }
    v.rowsDrawn = 0;
    $('galLiveScroll').hidden = false; $('galLiveText').hidden = true;
  } else {
    v.text = '';
    $('galLiveScroll').hidden = true; $('galLiveText').hidden = false; $('galLiveText').textContent = '';
  }
}

/** One strip: decoded off the main path (createImageBitmap), drawn IN ORDER (a later strip for the same rows wins). */
function onStrip(v: ViewState, buf: ArrayBuffer): void {
  const s = parseLiveStrip(buf);
  if (!s || !v.hello?.image) return;
  const blob = new Blob([s.png.slice()], { type: 'image/png' });
  const dec = typeof createImageBitmap === 'function' ? createImageBitmap(blob).catch(() => null) : Promise.resolve(null);
  v.draw = v.draw.then(async () => {
    const bmp = await dec;
    if (!bmp || V !== v) return;
    const cv = $('galLiveCanvas') as HTMLCanvasElement;
    const need = s.row0 + bmp.height;
    if (need > cv.height) {   // ★ WEFAX grows: keep what is drawn, double the room
      const keep = document.createElement('canvas'); keep.width = cv.width; keep.height = cv.height;
      keep.getContext('2d')?.drawImage(cv, 0, 0);
      cv.height = Math.max(need, cv.height * 2);
      const c2 = cv.getContext('2d');
      if (c2) { c2.fillStyle = v.hello?.ch === 3 ? '#000' : '#fff'; c2.fillRect(0, 0, cv.width, cv.height); c2.drawImage(keep, 0, 0); }
    }
    cv.getContext('2d')?.drawImage(bmp, 0, s.row0);
    bmp.close?.();
    v.rowsDrawn = Math.max(v.rowsDrawn, need);
    // ★ the canvas shows only what is drawn (the spare room below is clipped by the scroller's height)
    const sc = $('galLiveScroll');
    const shown = cv.clientWidth > 0 ? (v.rowsDrawn * cv.clientWidth) / cv.width : 0;
    sc.style.height = shown ? `${Math.min(shown, window.innerHeight * 0.6)}px` : '';
    if (v.follow) sc.scrollTop = Math.max(0, shown - sc.clientHeight);
  });
}

/** ★★ SAVED: the live view becomes the gallery item — the picture is fetched first, so the swap is instant. */
async function becomeSaved(v: ViewState, m: { name: string; title: string }): Promise<void> {
  $('galLiveStatus').textContent = 'saved to the gallery';
  try { v.ws?.close(); } catch { /* gone */ }
  await v.draw;
  const it = savedItemOf(v.hello, m);
  if (/\.(png|jpg)$/i.test(it.f)) {
    await new Promise<void>((res) => {
      const img = new Image();
      img.onload = () => res(); img.onerror = () => res();
      img.src = H.galUrl(`/vibeserver/gallery/file/${encodeURIComponent(it.f)}`);
      setTimeout(res, 15000);
    });
  }
  if (V !== v) return;   // ★ closed meanwhile
  liveClose();
  H.openSaved(it);
}
