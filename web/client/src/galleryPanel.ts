/**
 * galleryPanel.ts — THE GALLERY panel's code (b100 main.ts split, Stuart 11-29: the web page "as small as we can make it").
 * Moved out of main.ts unchanged: the list and its pages, the filters (kind, radio, range, quality), an opened item (text,
 * picture, the METEOR map outline, the FUNcube charts, the sky plot, a mesh log, TRANSLATE), fetched the
 * first time the gallery opens (main.ts galMod — the receiver's GALLERY key, the landing's, the SATELLITE window's).
 *  ★ What it reads of the rest of the page comes through GalleryHost (bindGallery), the same functions as before.
 *  ★ The panel's markup is index.html's (#galleryPanel), there from the start — the tour and the pad find it as before.
 */
import { passRecordHide, passRecordSetup } from './passRecordDom';
import { parseOutline, outlineOfItem, isOutlineItem, outlineKeyLabel, outlineKeyA11y, outlineWhyLine, outlineDownloadUrl, type Outline } from '../../../src/utils/lrptOutline';
import { drawOutline, outlineOn, setOutlineOn } from './lrptOutlineDom';
import { ismIsNodeCard } from './ism';
import { galleryPicName, galleryStripName, GALLERY_SKY_NAME } from '../../../src/utils/gallerySaveName';   // ★★ 12-14 one naming rule with the app
import { navGalSummary, NAV_GAL_WORDS } from '../../../src/services/navtexMap';
import { dscGalSummary, DSC_GAL_WORDS } from '../../../src/services/shippingMap';
import { addModeIcon } from './modeIconDom';
import { meshLogView, type MeshLogSource } from './meshLogDom';
import { isMeshLog, meshIsLive, meshLogTitle, meshNetIconId, meshNetOf, parseMeshLog, sameHourItems } from '../../../src/utils/meshLog';
import { tlmLoadPasses, tlmParseCsv, tlmSatOfTitle, type TlmPass } from '../../../src/utils/tlmCharts';
import { tlmChartsHtml, tlmEnsureCss } from './tlmChartsWeb';
import { galleryClampPage, galleryPageCount, galleryPageLabel, galleryPageQuery, galleryPagerSlots, type GalleryKinds, GALLERY_RANGES, GALLERY_RANGE_KEY, GALLERY_RANGE_HINT, galleryRangeOf, galleryRangeQuery, galleryRangePhrase, galleryKnowsRange, galleryRangeFooter,
         galleryKindsOf, galleryKindShown, galleryKindKeep, galleryKindCount, galleryCount, galleryLessSums } from '../../../src/utils/galleryPager';
import { logRadioChoices, keepRadioPick, radioQuery, heardByText, radioChipLabel, type LogRadio } from '../../../src/utils/logRadio';
import { parseSkyPlotJson, skyLegendSourcesHtml, skyModeOf, skyModesHtml, skyScopeOf, skyScopesHtml, skyPlotQuery, skyPlotSvg, skyRadioFromBase, skySceneFor, skySelKind, skySelValid, skySelWith, skySourceChipsHtml, skySourcesLine, skySummaryFor, SKY_LEGEND, SKY_PLOT_WHAT, SKY_SEL_ALL, type SkyMode, type SkyScope, type SkyPlotData, type SkySel } from '../../../src/utils/skyPlot';
import { galleryOriginTag, galleryOriginWords } from '../../../src/utils/galleryOrigin';
import { fileBodyStart, fileTextBase, navtexSnrLine, snrOfItem, snrRanges, splitOfItem, type NavtexQualityFields } from '../../../src/utils/navtexQuality';
import { snrLogHtml } from '../../../src/utils/snrColour';
import { paintSnrStrip, qualityBar, snrHBar, watchSnrStrip } from './navtexSnrDom';
import { CAPTURE_HELP, QUALITY_FILTERS, captureDetail, captureOf, captureVerdict, qualityQuery, type QualityFilter } from '../../../src/utils/captureQuality';
import { capChipEl, paintAct, paintGraph, paintStrip } from './captureQualityDom';
import { openDigiModesMap } from './digiMap';
import { digiGalCard, digiGalQuery, digiGalItemWindow } from '../../../src/utils/digiMapShared';
import { rowTitle as rowTitleOf } from '../../../src/utils/amateurSpots';
import { formatSize } from './recordings';
// ★★ b101 the owner's clean-up rules, one copy for the web gallery and the app's (GalleryOverlay)
import { galleryFilterQuery, galleryFilterWords, galleryDeleteError, galleryDeletedWords, galleryDeleteNames, galleryDeleteAll,
         galleryDeleteAllConfirm, GALLERY_SIGNIN_ENDED } from '../../../src/utils/galleryAdmin';
// ★★ b101 the DX key and the search, one copy for the web gallery and the app's
import { GALLERY_DX_KEY, GALLERY_DX_STEPS, GALLERY_DX_HINT, GALLERY_FAR_LABEL, GALLERY_FIND_PLACEHOLDER, galleryDxOf, galleryDxShown,
         galleryKnowsFind, galleryKnowsSnrSort, GALLERY_NEWEST_LABEL, GALLERY_STRONGEST_LABEL, GALLERY_STRONGEST_HINT, galleryViewQuery, galleryDistChip, galleryTitleText, galleryDxLabel, galleryDxStepLabel, galleryViewEmpty, galleryViewFooter,
         type GalleryDxView } from '../../../src/utils/galleryDx';
// ★★ b101 ROTATE in the item viewer, one copy for the web and the app
import { GALLERY_ROT_KEY, GALLERY_ROT_HINT, galleryRotNext, galleryRotsOf, galleryRotOf, galleryRotSet, galleryRotOk, galleryRotUrl,
         galleryRotLabel, type GalleryRot } from '../../../src/utils/galleryRotate';
// ★★ b101 LIVE NOW — items being received right now, and watching one (galleryLive.ts; the rules src/utils/galleryLive.ts)
import { bindLive, liveClose, liveListShow, liveListStop, liveRowsInsert, openLive } from './galleryLive';
import { galleryKnowsLive } from '../../../src/utils/galleryLive';
// ★★ b101 SHIFT + SLANT for a WEFAX chart in the item viewer (src/utils/galleryAlign.ts, one copy for the web and the app)
import { GALLERY_ALIGN_KEY, GALLERY_ALIGN_NONE, GALLERY_ALIGN_SETTLE_MS, GALLERY_SHIFT_STEPS, GALLERY_SLANT_STEPS, GALLERY_SHIFT_HINT,
         GALLERY_SLANT_HINT, galleryAlignsOf, galleryAlignOf, galleryAlignSet, galleryAlignNudge, galleryAlignOk, galleryAlignUrl,
         galleryAlignLabel, galleryAlignIsNone, type GalleryAlign } from '../../../src/utils/galleryAlign';

/** What the gallery uses of main.ts — handed in once (bindGallery) before anything here runs. */
export interface GalleryHost {
  P(path: string): string;
  basePath: string;
  standalone(): boolean;
  galUrl(path: string): string;
  galleryText(path: string): Promise<string | null>;
  navMapOpen(focus?: 'navtex' | 'ships' | 'dsc', key?: string): Promise<void>;
  ismGalMapOpen(it: GalleryItem): Promise<void>;
  navFetch(range: string): Promise<import('../../../src/services/navtexMap').NavReport | null>;
  dscGalFetch(): Promise<import('../../../src/services/shippingMap').DscPin[]>;
  translateSetup(o: { kind: string; title: string; body: string; btn: HTMLButtonElement; textEl: HTMLElement; note: HTMLElement; alive: () => boolean }): Promise<void>;
  /** ★★★ b101 signed in as the server's admin (the landing's ADMIN, or an admin session on the receiver) — the clean-up's
   *  controls are drawn only then; and the proof for its request ("vs_admin_ticket=…" or a fresh nonce pair; '' = none). */
  admin(): boolean;
  adminAuth(): Promise<string>;
}
let H: GalleryHost;
export function bindGallery(h: GalleryHost): void { H = h; }
const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;
const P = (path: string) => H.P(path);
const galUrl = (path: string) => H.galUrl(path);
const galleryText = (path: string) => H.galleryText(path);
const navMapOpen = (focus?: 'navtex' | 'ships' | 'dsc', key?: string) => H.navMapOpen(focus, key);
const ismGalMapOpen = (it: GalleryItem) => H.ismGalMapOpen(it);
const navFetch = (range: string) => H.navFetch(range);
const dscGalFetch = () => H.dscGalFetch();
const translateSetup: GalleryHost['translateSetup'] = (o) => H.translateSetup(o);

/** A fresh opening: the newest page, the top, no row open (the GALLERY keys, a new filter). */
export function galFromTop(): void { galPage = 1; galScroll = 0; galOpenedRow = -1; }
/** The receiver's GALLERY key and the SATELLITE window's: the newest page (where the list was scrolled is kept, as before). */
export function galPageOne(): void { galPage = 1; }
/** The viewer closed: a translation, a sky plot or charts still on their way are dropped (closeGalleryViewer). */
export function galClosed(): void { pskrRateEnd(); amLiveEnd(); galTrReset(); galSkySeq++; galTlmSeq++; liveClose(); liveListStop(); }
/* ★★ b101 LIVE NOW's view of the panel (bound on first use: H is set by then) */
let liveBound = false;
function liveBind(): void {
  if (liveBound) return;
  liveBound = true;
  bindLive({
    galUrl: (p) => galUrl(p),
    basePath: H.basePath,
    showView: () => {
      galScroll = $('galleryPanel').scrollTop; galOpenedRow = -1;
      galMeshHide();
      $('galList').hidden = true; $('galFilter').hidden = true; $('galRadio').hidden = true; $('galRange').hidden = true; $('galDx').hidden = true;
      $('galQf').hidden = true; $('galQHelp').hidden = true; $('galPager').hidden = true; $('galView').hidden = false; liveListShow(false);
      $('galAdmin').hidden = true; galViewing = true;
      galAlignHide();   // ★★ (Stuart 12-04) SHIFT / SLANT work on a SAVED chart only — never dead keys over a live one
      galSkySeq++; if (document.getElementById('galSky')) galSkyEl().hidden = true;
      galTlmSeq++; if (document.getElementById('galCharts')) galChartsEl().hidden = true;
      $('galleryPanel').scrollTop = 0;
      $('galBack').focus({ preventScroll: true });
    },
    openSaved: (it) => { void openGalleryItem(it as unknown as GalleryItem); },
    listChanged: () => {   // ★★ a LIVE NOW item finished: page 1 again, where the reader was
      const top = $('galleryPanel').scrollTop;
      void renderGallery(1).then(() => { $('galleryPanel').scrollTop = top; });
    },
    listShowing: () => galPage === 1 && !$('galList').hidden && $('galView').hidden && !!document.getElementById('galleryPanel')?.classList.contains('open'),
  });
}
/** A filter key (#galFilter [data-kind]) pressed: its kind, lit, from its newest page. */
export function galSetKind(b: HTMLButtonElement): void {
  galKind = b.dataset.kind || '';
  for (const o of Array.from($('galFilter').querySelectorAll('[data-kind]'))) o.classList.toggle('on', o === b);
  galPage = 1; galScroll = 0; galOpenedRow = -1;   // ★ a new filter starts at its newest page
  void renderGallery(1);
}
export { renderGallery, galleryBack, galTrReset, galOutlineToggle };
/* ★★ b101 ONLY THE KIND KEYS THIS SERVER HAS (Stuart 12-03, the RX888's gallery showed METEOR, FUNCUBE, ORBCOMM, SONDES, VOR,
 *  BALLOONS… "this server will never have"). gallery.json's "kinds" (the whole store's counts) decides: ALL always, every
 *  other key only while it covers an item (a group key such as DIGITAL SPOTS while any member does — galleryPager.ts), its
 *  count small after its name ("WEFAX 43"); the row keeps its order. No "kinds" (an older server): every key, as before.
 *  The key's own word is kept in data-label (the footer and the clean-up's confirm read it, never the count). */
function galKindsPaint(ks: ReturnType<typeof galleryKindsOf>, pick: string): void {
  for (const b of Array.from($('galFilter').querySelectorAll('[data-kind]')) as HTMLElement[]) {
    const id = b.dataset.kind || '';
    if (id === PSKR_KIND) { b.classList.toggle('on', id === pick); continue; }   // ★★ 12-10 its own rule (pskrKeyCheck)
    if (b.dataset.label === undefined) b.dataset.label = (b.textContent || '').trim();
    b.hidden = !galleryKindShown(id, ks, galSumOk);
    b.classList.toggle('on', id === pick);
    const cnt = galleryKindCount(id, ks, galSumOk);   // ★★ 12-10 AMATEUR SPOTS counts the summary cards; CW / PSK their text runs
    let n = b.querySelector('.galN') as HTMLElement | null;
    if (cnt > 0) {
      if (!n) { n = document.createElement('span'); n.className = 'galN'; n.style.fontSize = '0.75em'; n.style.opacity = '0.7'; b.appendChild(n); }
      n.textContent = ` ${galleryCount(cnt)}`;
      b.setAttribute('aria-label', `${b.dataset.label}, ${galleryCount(cnt)} item${cnt === 1 ? '' : 's'}`);
    } else { n?.remove(); b.removeAttribute('aria-label'); }
  }
}
const galKindWord = (el: Element | null | undefined) => ((el as HTMLElement | null)?.dataset?.label ?? el?.textContent ?? '').trim();
/** ★★★ b101 the admin signed out (or in) while the gallery is open: its clean-up controls follow at once. */
export function galAdminChanged(): void {
  if (!H.admin()) { galSelecting = false; galSel.clear(); }
  if (!$('galList').hidden) { galAdminPaint(); galTicksPaint(); }
  $('galDel').hidden = !H.admin() || !galViewing;
}

// ── ★★ V12 THE GALLERY (2026-10-22) ──────────────────────────────────────────────────────────────────────────────
// What THIS SERVER's decoders heard: background decoding while nobody listened (Stuart, for NickB's NAVTEX the night
// Storm Austen came in), and listeners' own decoders. The server keeps it (vibe_gallery.h) and serves it read-only;
// this lists it newest first, filters by decoder, opens a text item inline and downloads any item.
// ★ Text from the air is shown with textContent, never as HTML.
export interface GalleryItem extends NavtexQualityFields {   // ★ beta96 NAVTEX decode quality + SNR timeline (navtexQuality.ts)
                        f: string; k: string; o: string; t: number; hz: number; m: string; d: string; p: string; r: string;
                        title: string; partial?: boolean; wl?: boolean; bytes: number; s?: string; dn?: string;
                        /** ★ V12 DSC: 3 distress · 2 urgency · 1 safety; and the position the item is about, for MAP. */
                        lv?: number; plat?: number; plon?: number;
                        /** ★ V12 beta92 the radio(s) that heard it ("a1b2c3d4[,…]"; absent = unknown — vibe_log_radio.h). */
                        ri?: string;
                        /** ★ V12 METEOR LRPT: the pass's map outline item, or why it has none (lrptOutline.ts outlineOfItem). */
                        geo?: string; gw?: string;
                        /** ★★ b98 an hourly mesh log (kind "meshlog"): its network, messages kept, past the cap (meshLog.ts). */
                        mnet?: string; mn?: number; mx?: number;
                        /** ★★ beta98 the SNR + capture health record (src/utils/captureQuality.ts captureOf); absent = none. */
                        cq?: unknown;
                        /** ★★ b101 the transmitter's distance, km (vibe_gallery_dx.h; absent = not measured / an older server). */
                        dx?: number }
let galKind = '';
/* ★★ 12-10 THE PSK REPORTER TAB (Stuart's design, modelled on his UberSDR badge; replaces beta90's one-line RANK card):
 *  a key in the kind row, drawn ONLY while the server reports to PSK Reporter (ranks.json "on"); pressed, the list's place
 *  shows this server's places, trends, its 24 h graph, every band (and how far from No. 50 where not listed) and WSPR.
 *  Its drawing is its own chunk (lazy/pskrTab.ts), fetched the first time the tab opens. */
const PSKR_KIND = 'pskr';
let pskrSeq = 0;
let pskrRateStop: (() => void) | null = null;   // ★★ 12-10 the "currently sending" refresh, while the tab is open
function pskrRateEnd(): void { pskrRateStop?.(); pskrRateStop = null; }
/** Show the PSK REPORTER key only while reporting is on; a tab open on a server that stopped falls back to ALL. */
function pskrKeyCheck(): void {
  const key = $('galFilter').querySelector(`[data-kind="${PSKR_KIND}"]`) as HTMLElement | null;
  if (!key) return;
  void fetch(galUrl('/vibeserver/gallery/ranks.json'), { cache: 'no-store' }).then((r) => (r.ok ? r.json() : null)).then((j) => {
    const on = !!j && j.on === true;
    key.hidden = !on;
    if (!on && galKind === PSKR_KIND) { galKind = ''; galFromTop(); for (const o of Array.from($('galFilter').querySelectorAll('[data-kind]'))) o.classList.toggle('on', (o as HTMLElement).dataset.kind === ''); void renderGallery(1); }
  }).catch(() => { key.hidden = true; });
}
async function renderPskr(): Promise<void> {
  const seq = ++pskrSeq;
  pskrRateEnd();
  const host = $('galList'), note = $('galNote');
  $('galView').hidden = true; host.hidden = false; $('galFilter').hidden = false;
  for (const id of ['galRadio', 'galRange', 'galDx', 'galQf', 'galQHelp', 'galAdmin', 'galPager']) $(id).hidden = true;
  liveListStop();
  note.textContent = '';
  host.innerHTML = '<div class="sres"><span class="n">Loading…</span></div>';
  const get = (p: string) => fetch(galUrl(p), { cache: 'no-store' }).then((r) => (r.ok ? r.json() : null)).catch(() => null);
  // ★★ 12-14 + the saved CLOSE OF PLAY days (ranks-days.json) — asked only here, when the tab opens
  const [now, hist, days, mod] = await Promise.all([get('/vibeserver/gallery/ranks.json'), get('/vibeserver/gallery/ranks-history.json'),
    get('/vibeserver/gallery/ranks-days.json'), import('./lazy/pskrTab').catch(() => null)]);
  if (seq !== pskrSeq || galKind !== PSKR_KIND) return;
  if (!mod) { host.innerHTML = ''; note.textContent = 'The PSK Reporter tab did not load — try again.'; return; }
  if (!now || now.on !== true) { host.innerHTML = ''; note.textContent = 'This server is not reporting to PSK Reporter.'; return; }
  const rateBox = mod.renderPskrTab(host, now, hist && hist.on === true ? hist : null, Date.now() / 1000, days && Array.isArray(days.days) ? days : null);
  // ★★ 12-10 "currently sending", every 10 s ONLY while this tab shows in an open gallery and the page is seen
  pskrRateStop = mod.startRate(rateBox, () => get('/vibeserver/gallery/pskr-rate.json'),
    () => seq === pskrSeq && galKind === PSKR_KIND && !$('galList').hidden && $('galView').hidden && !!document.getElementById('galleryPanel')?.classList.contains('open'));
}
/* ★★ 12-10 AMATEUR SPOTS (Stuart 12-10 — DIGITAL SPOTS renamed: it holds CW, PSK and RTTY spots too). The ft8 key, on a
 *  server that knows ?nosum=1 (gallery.json "sum":true — vibe_spot_history.h): DECODING NOW at the top (spots a minute and
 *  countries by mode, every 10 s while the tab is open and the page seen), the DIGI MODES MAP row, then ONE HOURLY HISTORY
 *  in place of the per-dial summary cards — which no list shows any more (ALL included; every list asks nosum=1). The
 *  time range and the search apply to the history; the radio, quality and DX keys do not (a summary has none of them).
 *  A row opens its hour's card. An older server: the ft8 key lists its cards, as DIGITAL SPOTS did. Drawn by lazy/amateurTab.ts. */
/** ★★★ V12 beta90 THE DIGI MODES MAP row — every station this server's station store holds (background decoding and every
 *  listener), MAP opens it; handed to `place` only when the store answers with a station (an older server, or one that heard
 *  nothing: no row). On the first page of ALL and the spots keys, and under AMATEUR SPOTS' live readout (12-10). */
function galDigiRow(place: (row: HTMLElement) => void): void {
  void fetch(galUrl(digiGalQuery(Date.now() / 1000) + radioQuery(galRadio)), { cache: 'no-store' })
    .then((r) => (r.ok ? r.json() : null)).then((j) => {
      const card = digiGalCard(j);   // ★ beta92 src/utils/digiMapShared.ts — the app's gallery says the same
      if (!card) return;
      const row = document.createElement('div'); row.className = 'sres galDigi'; row.tabIndex = 0; row.setAttribute('role', 'button');
      const f = document.createElement('span'); f.className = 'f'; f.textContent = 'SPOTS';
      const n = document.createElement('span'); n.className = 'n';
      n.appendChild(document.createTextNode(card.title));
      n.appendChild(document.createElement('br'));
      const src = document.createElement('span'); src.className = 'src';
      src.textContent = card.src;
      n.appendChild(src);
      const go = () => openDigiModesMap({ layer: 'spots', window: 'all' });
      const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.id = 'galDigiMap'; mb.textContent = 'MAP';
      mb.title = 'Every station heard, on the DIGI MODES MAP'; mb.setAttribute('aria-label', 'Stations heard, on the digi modes map');
      mb.onclick = (e) => { e.stopPropagation(); go(); };
      mb.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') e.stopPropagation(); };
      row.onclick = go;
      row.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); go(); } };
      row.appendChild(f); row.appendChild(n); row.appendChild(mb);
      place(row);
    }).catch(() => {});
}
const AM_KIND = 'ft8';
let galSumOk = false;
let amSeq = 0;
let amLiveStop: (() => void) | null = null;
function amLiveEnd(): void { amLiveStop?.(); amLiveStop = null; }
const AM_FIND_PLACEHOLDER = 'Band or mode — 20m, FT8, CW…';
async function renderAmateur(): Promise<void> {
  const seq = ++amSeq;
  amLiveEnd();
  const host = $('galList'), note = $('galNote');
  $('galView').hidden = true; host.hidden = false; $('galFilter').hidden = false;
  for (const id of ['galRadio', 'galQf', 'galQHelp', 'galAdmin', 'galPager']) $(id).hidden = true;
  liveListStop();
  galViewing = false; $('galDel').hidden = true;
  renderGalRange(galRangeOk);
  renderGalDx(false, galFindOk);
  note.textContent = '';
  host.innerHTML = '<div class="sres"><span class="n">Loading…</span></div>';
  const get = (p: string) => fetch(galUrl(p), { cache: 'no-store' }).then((r) => (r.ok ? r.json() : null)).catch(() => null);
  const [hist, mod] = await Promise.all([get(`/vibeserver/gallery/spots-history.json?v=1${galleryRangeQuery(galRange)}`),
    import('./lazy/amateurTab').catch(() => null)]);
  if (seq !== amSeq || galKind !== AM_KIND) return;
  if (!mod) { host.innerHTML = ''; note.textContent = 'The AMATEUR SPOTS tab did not load — try again.'; return; }
  const nowSec = Date.now() / 1000;
  const { live, mapSlot } = mod.renderAmateurTab(host, hist, { nowSec, rangeWords: galleryRangePhrase(galRange), find: galFind,
    // ★★ 12-11 a band opened reads its cards' per-mode counts (small text files, only on that press)
    read: (f) => fetch(galUrl(`/vibeserver/gallery/file/${encodeURIComponent(f)}`), { cache: 'no-store' }).then((r) => (r.ok ? r.text() : null)).catch(() => null),
    open: (r) => {
      const it: GalleryItem = { f: r.f!, k: r.k || 'ft8', o: r.o || 'background', t: r.t || r.h, hz: r.hz || 0, m: '', d: '', p: '', r: '',
                                title: rowTitleOf(r), bytes: 0 };
      galScroll = $('galleryPanel').scrollTop; galOpenedRow = -1; void openGalleryItem(it);
    } });
  note.textContent = 'Spots from background decoding and listeners’ decoders, every radio on this server. Times are UTC.';
  amLiveStop = mod.startLive(live, () => get('/vibeserver/gallery/spots-live.json'),
    () => seq === amSeq && galKind === AM_KIND && galSumOk && !$('galList').hidden && $('galView').hidden && !!document.getElementById('galleryPanel')?.classList.contains('open'));
  if (!H.standalone()) galDigiRow((row) => { if (seq === amSeq && galKind === AM_KIND) mapSlot.appendChild(row); });
}
/* ★★ V12 beta92 THE RADIO FILTER (src/utils/logRadio.ts, docs/v12/LOG-RADIO-FILTER.md): the gallery stays one per server;
 *  a row of radio chips — ALL RADIOS · each radio by its name — appears only when the list holds items from two or more
 *  radios, and asks the server for that radio's items (radio=, a view: nothing is split or deleted). */
let galRadio = '';
let galRadios: LogRadio[] | null = null;
function renderGalRadioRow(choices: LogRadio[] | null) {
  const row = $('galRadio');
  galRadios = choices;
  row.hidden = !choices;
  row.innerHTML = '';
  if (!choices) return;
  const mk = (id: string, label: string) => {
    const b = document.createElement('button'); b.className = 'btn' + (galRadio === id ? ' on' : ''); b.dataset.radio = id;
    b.textContent = label; b.setAttribute('aria-pressed', galRadio === id ? 'true' : 'false');
    b.title = id ? `Only what ${label.split(' · ')[0]} heard (and anything kept before radios were recorded)` : 'Every radio on this server';
    b.onclick = () => { galRadio = id; galPage = 1; galScroll = 0; galOpenedRow = -1; void renderGallery(1); };
    row.appendChild(b);
  };
  mk('', 'ALL RADIOS');
  for (const c of choices) mk(c.id, radioChipLabel(c));
}
/* ★★ V12 beta92 THE TIME RANGE (Stuart, 2026-11-23: "the gallery needs some sorting last hour last day last week last
 *  month buttons"): the maps' keys — 1 H · 24 H · 7 DAYS · 30 DAYS · ALL — asking the server for since= (a view: the
 *  page and its total narrow; nothing is deleted). Remembered in this browser; default ALL. Drawn only when the server
 *  says it knows since= ("since" in its answer) — an older server would ignore it, and keys that change nothing are dead. */
let galRange = galleryRangeOf((() => { try { return localStorage.getItem(GALLERY_RANGE_KEY); } catch { return null; } })());
let galRangeOk = false;
/* ★★ beta98 THE QUALITY FILTERS (Stuart 11-28: words, not dB): COMPLETE ONLY, NO LOSS ON OUR SIDE and GOOD · MODERATE · POOR —
 *  each item's OWN per-mode colour band (a dB figure across modes means nothing: −15 is a good FT8 and a lost AIS). Views
 *  of the server's list (gallery.json ?complete=1 &clean=1 &q=good|moderate|poor), drawn only on "qf":true. This visit only. */
let galQf: QualityFilter = '';
let galComplete = false, galNoLoss = false;
let galQfOk = false;
function renderGalQf(ok: boolean) {
  const row = $('galQf');
  galQfOk = ok;
  row.hidden = !ok; $('galQHelp').hidden = !ok;
  $('galQHelpText').textContent = CAPTURE_HELP;
  const sync = () => {
    for (const b of Array.from(row.querySelectorAll('.btn')) as HTMLElement[]) {
      const on = b.dataset.qf === 'complete' ? galComplete : b.dataset.qf === 'noloss' ? galNoLoss : b.dataset.qf === galQf;
      b.classList.toggle('on', on); b.setAttribute('aria-pressed', on ? 'true' : 'false');
    }
  };
  if (row.childElementCount) { sync(); return; }
  const key = (into: HTMLElement, id: string, label: string, title: string, go: () => void) => {
    const b = document.createElement('button'); b.type = 'button'; b.className = 'btn'; b.dataset.qf = id;
    b.textContent = label; b.title = title; b.setAttribute('aria-label', title);
    b.onclick = () => { go(); galPage = 1; galScroll = 0; galOpenedRow = -1; sync(); void renderGallery(1); };
    into.appendChild(b);
  };
  // ★ compact on a phone: COMPLETE ONLY and NO LOSS ON OUR SIDE (switches), then ALL · GOOD · MODERATE · POOR as ONE joined segment
  // (each in its own .qseg — never the global .seg, whose buttons are 11 px)
  const one = document.createElement('span'); one.className = 'qseg'; row.appendChild(one);
  key(one, 'complete', 'COMPLETE ONLY', 'Only items received to their end (no partial pictures or messages)', () => { galComplete = !galComplete; });
  const two = document.createElement('span'); two.className = 'qseg'; row.appendChild(two);
  key(two, 'noloss', 'NO LOSS ON OUR SIDE', 'Hide items where capture was lost on our side (⚠)', () => { galNoLoss = !galNoLoss; });
  const seg = document.createElement('span'); seg.className = 'qseg'; row.appendChild(seg);
  for (const f of QUALITY_FILTERS) key(seg, f.id, f.label, f.title, () => { galQf = f.id; });
  sync();
}
/* ★★ b101 THE DX KEY AND THE SEARCH (Stuart 12-04: "add a DX button, that would be great" — Tokyo JMH was missed among the
 *  everyday Pinneberg charts): views of the server's list (gallery.json ?dx= &sort=dx &find=), each drawn only when the
 *  server says it knows it — "find":true for the box, "dxMax" past the nearest threshold for DX (galleryDx.ts: no dead
 *  keys). The threshold is remembered in this browser; DX on / off and the search are this visit's. */
let galDxOn = false, galFar = false, galFind = '';
/** ★★ 12-13 NEWEST | STRONGEST (Stuart: "a button to switch between newest and strongest") — and does this server know it. */
let galStrong = false, galSnrOk = false;
let galDxKm = galleryDxOf((() => { try { return localStorage.getItem(GALLERY_DX_KEY); } catch { return null; } })());
let galDxOk = false, galFindOk = false;
let galFindTimer: ReturnType<typeof setTimeout> | null = null;
function galView(): GalleryDxView { return { dx: galDxOn, dxKm: galDxKm, far: galFar, find: galFind, strong: galStrong }; }
function galViewQ(): string { return galleryViewQuery(galView(), galDxOk, galFindOk, galSnrOk); }
/* ★★ b101 ROTATE (Stuart 12-04: the DWD schedule on 7880 kHz is sent sideways): 90° clockwise a press, remembered per item
 *  in this browser. The server turns the picture (?rot=, vibe_gallery_rotate.h), so what is shown and what DOWNLOAD saves
 *  are the same, a strip or an outline download turns with it, and the original is never changed. While turned, the
 *  on-screen strip and outline (drawn for the upright picture) are put away; their downloads still carry them, turned. */
let galRotServer = false;
let galRots = galleryRotsOf((() => { try { return localStorage.getItem(GALLERY_ROT_KEY); } catch { return null; } })());
let galRotNow: GalleryRot = 0;
function galRotPaint(it: GalleryItem, url: string) {
  const key = $('galRot') as HTMLButtonElement, img = $('galImg') as HTMLImageElement;
  const can = galleryRotOk(it.f, { rot: galRotServer });
  galRotNow = can ? galleryRotOf(galRots, it.f) : 0;
  key.hidden = !can;
  key.textContent = galleryRotLabel(galRotNow); key.title = GALLERY_ROT_HINT;
  key.classList.toggle('on', !!galRotNow); key.setAttribute('aria-label', `Rotate the picture 90 degrees clockwise (now ${galRotNow} degrees)`);
  key.onclick = () => {
    const d = galleryRotNext(galRotNow);
    galRots = galleryRotSet(galRots, it.f, d);
    try { localStorage.setItem(GALLERY_ROT_KEY, JSON.stringify(galRots)); } catch { /* private browsing */ }
    galRotPaint(it, url);
  };
  if (/\.(png|jpg)$/i.test(it.f)) { const src = galleryRotUrl(url, galRotNow); if (img.getAttribute('src') !== src) img.src = src; }
  const dl = $('galDl') as HTMLAnchorElement;
  dl.download = galleryPicName(it.dn || it.f, galAlNow, galRotNow);   // ★★ b101 "… aligned.png" when shifted, "… rotated 90.png" (gallerySaveName.ts — the app's too)
  galCapSetup(it, url);
  galOutlinePaint();
}
/* ★★ b101 SHIFT + SLANT (Stuart 12-04: a weak WEFAX chart the server could not align is saved split round its margin bar, or
 *  leaning): nudges, remembered per item in this browser. The server moves the chart (?shift=&slant=, vibe_gallery_shift.h)
 *  BEFORE a strip or a turn, so what is shown and what every DOWNLOAD saves are one picture; the original is never changed.
 *  The picture is asked for again GALLERY_ALIGN_SETTLE_MS after the last press (a run of presses = one fetch). */
let galAlServer = false;
let galAligns = galleryAlignsOf((() => { try { return localStorage.getItem(GALLERY_ALIGN_KEY); } catch { return null; } })());
let galAlNow: GalleryAlign = GALLERY_ALIGN_NONE;
let galAlTimer: ReturnType<typeof setTimeout> | null = null;
function galAlignHide() {
  if (galAlTimer) { clearTimeout(galAlTimer); galAlTimer = null; }
  galAlNow = GALLERY_ALIGN_NONE;
  const row = document.getElementById('galAlign'); if (row) row.hidden = true;
}
/** The item's picture URL with its shift + slant, and every key that saves it, from `base` (the plain file URL). */
function galAlignShow(it: GalleryItem, base: string) {
  const url = galleryAlignUrl(base, galAlNow);
  const dl = $('galDl') as HTMLAnchorElement;
  dl.href = url + (url.includes('?') ? '&' : '?') + 'download=1';
  galOutlineSetup(it, url);
  galRotPaint(it, url);   // the src, DOWNLOAD's name, WITH STRIP (galCapSetup) and DOWNLOAD's href (galOutlinePaint)
}
function galAlignPaint(it: GalleryItem, base: string) {
  const row = $('galAlign');
  const can = galleryAlignOk(it, { al: galAlServer });
  row.hidden = !can;
  if (!can) { galAlNow = GALLERY_ALIGN_NONE; return; }
  row.textContent = '';
  const read = document.createElement('span'); read.className = 'hint galAlRead';
  const paintRead = () => { read.textContent = galleryAlignLabel(galAlNow); };
  const press = (what: 's' | 'k', step: number) => {
    galAlNow = galleryAlignNudge(galAlNow, what, step);
    galAligns = galleryAlignSet(galAligns, it.f, galAlNow);
    try { localStorage.setItem(GALLERY_ALIGN_KEY, JSON.stringify(galAligns)); } catch { /* private browsing */ }
    paintRead(); reset.disabled = galleryAlignIsNone(galAlNow);
    if (galAlTimer) clearTimeout(galAlTimer);
    galAlTimer = setTimeout(() => { galAlTimer = null; galAlignShow(it, base); }, GALLERY_ALIGN_SETTLE_MS);
  };
  // ★ each word stays with its keys when the row wraps (a phone: SHIFT's group, then SLANT's)
  let grp: HTMLElement = row;
  const group = () => { grp = document.createElement('span'); grp.className = 'galAlGrp'; row.appendChild(grp); };
  const key = (label: string, title: string, fn: () => void) => {
    const b = document.createElement('button'); b.className = 'btn'; b.textContent = label; b.title = title; b.setAttribute('aria-label', title);
    b.onclick = fn; grp.appendChild(b); return b;
  };
  const word = (t: string, hint: string) => { const w = document.createElement('span'); w.className = 'galAlWord'; w.textContent = t; w.title = hint; grp.appendChild(w); };
  // ◀ moves the picture left (shift +), ▶ right; ‹ leans the bottom left (slant +), › right
  group(); word('SHIFT', GALLERY_SHIFT_HINT);
  const [sBig, sSmall] = [Math.abs(GALLERY_SHIFT_STEPS[0]), Math.abs(GALLERY_SHIFT_STEPS[1])];
  key('\u25c0\u25c0', `Move the chart ${sBig} px left`, () => press('s', sBig));
  key('\u25c0', `Move the chart ${sSmall} px left`, () => press('s', sSmall));
  key('\u25b6', `Move the chart ${sSmall} px right`, () => press('s', -sSmall));
  key('\u25b6\u25b6', `Move the chart ${sBig} px right`, () => press('s', -sBig));
  group(); word('SLANT', GALLERY_SLANT_HINT);
  const [kBig, kSmall] = [Math.abs(GALLERY_SLANT_STEPS[0]), Math.abs(GALLERY_SLANT_STEPS[1])];
  key('\u00ab', `Lean the bottom ${kBig} px per 1000 lines left`, () => press('k', kBig));
  key('\u2039', `Lean the bottom ${kSmall} px per 1000 lines left`, () => press('k', kSmall));
  key('\u203a', `Lean the bottom ${kSmall} px per 1000 lines right`, () => press('k', -kSmall));
  key('\u00bb', `Lean the bottom ${kBig} px per 1000 lines right`, () => press('k', -kBig));
  group();
  const reset = key('RESET', 'Back to the chart as saved', () => { press('s', -galAlNow.s); press('k', -galAlNow.k); });
  reset.disabled = galleryAlignIsNone(galAlNow);
  grp.appendChild(read); paintRead();
}
function renderGalDx(dxOk: boolean, findOk: boolean) {
  const row = $('galDx');
  galDxOk = dxOk; galFindOk = findOk;
  /* ★★ 12-14 NEWEST | STRONGEST orders the PICTURE list only: AMATEUR SPOTS' history (spots-history.json) has no order to
   *  ask for, so the key there was dead — and a press silently re-ordered the next picture list. Not drawn under it (the
   *  app's rule; PSK REPORTER hides the whole row). */
  const ordOk = galSnrOk && !(galKind === AM_KIND && galSumOk);
  row.hidden = !dxOk && !findOk && !ordOk;
  const go = () => { galPage = 1; galScroll = 0; galOpenedRow = -1; void renderGallery(1); };
  if (!row.childElementCount) {
    const box = document.createElement('input'); box.type = 'search'; box.id = 'galFind';
    box.placeholder = GALLERY_FIND_PLACEHOLDER; box.setAttribute('aria-label', 'Search the gallery by station, call sign or frequency');
    box.autocomplete = 'off'; box.spellcheck = false; box.maxLength = 80;
    box.oninput = () => {
      if (galFindTimer) clearTimeout(galFindTimer);
      galFindTimer = setTimeout(() => { galFindTimer = null; if (box.value !== galFind) { galFind = box.value; go(); } }, 350);
    };
    box.onkeydown = (e) => {
      e.stopPropagation();   // ★ typing never reaches the page's keyboard shortcuts
      if (e.key === 'Enter') { if (galFindTimer) { clearTimeout(galFindTimer); galFindTimer = null; } galFind = box.value; go(); }
      if (e.key === 'Escape' && box.value) { e.preventDefault(); box.value = ''; galFind = ''; go(); }
    };
    row.appendChild(box);
    const seg = document.createElement('span'); seg.className = 'dxSeg'; seg.id = 'galDxSeg'; row.appendChild(seg);
    const b = document.createElement('button'); b.type = 'button'; b.className = 'btn'; b.id = 'galDxBtn'; b.title = GALLERY_DX_HINT;
    b.onclick = () => { galDxOn = !galDxOn; if (!galDxOn) galFar = false; renderGalDx(galDxOk, galFindOk); go(); };
    seg.appendChild(b);
    const sel = document.createElement('select'); sel.className = 'btn'; sel.id = 'galDxKm';
    sel.setAttribute('aria-label', 'How far counts as DX'); sel.title = 'How far counts as DX — remembered in this browser';
    for (const km of GALLERY_DX_STEPS) { const o = document.createElement('option'); o.value = String(km); o.textContent = galleryDxStepLabel(km); sel.appendChild(o); }
    sel.onchange = () => {
      galDxKm = galleryDxOf(sel.value);
      try { localStorage.setItem(GALLERY_DX_KEY, String(galDxKm)); } catch { /* private browsing */ }
      renderGalDx(galDxOk, galFindOk);
      if (galDxOn) go(); else void renderGallery(galPage);   // ★ the badges follow the threshold even with DX off
    };
    seg.appendChild(sel);
    const far = document.createElement('button'); far.type = 'button'; far.className = 'btn'; far.id = 'galFar'; far.textContent = GALLERY_FAR_LABEL;
    far.title = 'The most distant first'; far.onclick = () => { galFar = !galFar; renderGalDx(galDxOk, galFindOk); go(); };
    row.appendChild(far);
    // ★★ 12-13 NEWEST | STRONGEST — one joined pair; STRONGEST orders the whole filtered list best signal first
    const ord = document.createElement('span'); ord.className = 'dxSeg'; ord.id = 'galOrder';
    ord.setAttribute('role', 'group'); ord.setAttribute('aria-label', 'Order the gallery');
    for (const [id, label, title] of [['new', GALLERY_NEWEST_LABEL, 'Newest first'], ['snr', GALLERY_STRONGEST_LABEL, GALLERY_STRONGEST_HINT]] as const) {
      const k = document.createElement('button'); k.type = 'button'; k.className = 'btn'; k.dataset.ord = id;
      k.textContent = label; k.title = title; k.setAttribute('aria-label', title);
      k.onclick = () => { const want = id === 'snr'; if (want === galStrong) return; galStrong = want; renderGalDx(galDxOk, galFindOk); go(); };
      ord.appendChild(k);
    }
    row.appendChild(ord);
  }
  {   const ord = $('galOrder');
      ord.hidden = !ordOk;
      for (const k of Array.from(ord.children) as HTMLElement[]) {
        const on = (k.dataset.ord === 'snr') === galStrong;
        k.classList.toggle('on', on); k.setAttribute('aria-pressed', on ? 'true' : 'false');
      } }
  const box = $('galFind') as HTMLInputElement;
  box.hidden = !findOk;
  box.placeholder = galKind === AM_KIND && galSumOk ? AM_FIND_PLACEHOLDER : GALLERY_FIND_PLACEHOLDER;   // ★★ 12-10 the history's words
  if (document.activeElement !== box && box.value !== galFind) box.value = galFind;
  $('galDxSeg').hidden = !dxOk;
  const b = $('galDxBtn');
  b.textContent = galDxOn ? galleryDxLabel(galDxKm) : 'DX';
  b.classList.toggle('on', galDxOn); b.setAttribute('aria-pressed', galDxOn ? 'true' : 'false');
  ($('galDxKm') as HTMLSelectElement).value = String(galDxKm);
  const far = $('galFar');
  far.hidden = !dxOk || !galDxOn || galStrong;   // ★ STRONGEST wins over furthest first
  far.classList.toggle('on', galFar); far.setAttribute('aria-pressed', galFar ? 'true' : 'false');
}
function renderGalRange(ok: boolean) {
  const row = $('galRange');
  galRangeOk = ok;
  row.hidden = !ok;
  row.title = GALLERY_RANGE_HINT;
  if (row.childElementCount) {
    for (const b of Array.from(row.children) as HTMLElement[]) {
      const on = b.dataset.rng === galRange;
      b.classList.toggle('on', on); b.setAttribute('aria-pressed', on ? 'true' : 'false');
    }
    return;
  }
  for (const x of GALLERY_RANGES) {
    const b = document.createElement('button'); b.type = 'button'; b.dataset.rng = x.id;
    b.className = 'btn' + (galRange === x.id ? ' on' : ''); b.textContent = x.label;
    b.setAttribute('aria-pressed', galRange === x.id ? 'true' : 'false'); b.setAttribute('aria-label', x.words); b.title = x.words;
    b.onclick = () => {
      galRange = x.id;
      try { localStorage.setItem(GALLERY_RANGE_KEY, x.id); } catch { /* private browsing */ }
      galPage = 1; galScroll = 0; galOpenedRow = -1;   // ★ a new range starts at its newest page
      renderGalRange(true);
      void renderGallery(1);
    };
    row.appendChild(b);
  }
}
/* ★★ beta91 a FUNcube pass item (its .csv, vibe_fctlm_gallery.h) opens as its charts — the pass, and the passes up to it —
 *  in #galCharts (made here, beside #galText); DOWNLOAD still saves the CSV. */
let galTlmSeq = 0;
function galChartsEl(): HTMLElement {
  let el = document.getElementById('galCharts');
  if (!el) {
    el = document.createElement('div'); el.id = 'galCharts'; el.hidden = true;
    $('galWrap').parentElement!.insertBefore(el, $('galWrap'));
    tlmEnsureCss();
  }
  return el;
}
function galShowTlm(it: GalleryItem, body: string): boolean {
  const pass = tlmParseCsv(body);
  if (!pass) return false;
  const el = galChartsEl();
  const seq = ++galTlmSeq;
  let across: TlmPass[] | null = null, all = false;
  const paint = () => { el.innerHTML = tlmChartsHtml({ pass, live: false, across, width: el.clientWidth || $('galView').clientWidth || 320, all }); };
  el.onclick = (e) => { if ((e.target as HTMLElement).closest('[data-act="tlmall"]')) { all = !all; paint(); } };
  $('galText').hidden = true; el.hidden = false;
  paint();
  void tlmLoadPasses(galleryText, tlmSatOfTitle(it.title), it.t).then((x) => { if (seq === galTlmSeq) { across = x; paint(); } });
  return true;
}
/* ★★ 2026-11-24 THE SKY PLOT in the gallery (docs/v12/SKY-PLOT.md, src/utils/skyPlot.ts — the app draws the same dome):
 *  where this server's aerials hear the satellites, one dot per 5 s of decodes, coloured by SNR, grey where a bird was
 *  tracked but nothing decoded. Opened from its standing row (page 1 of ALL / ORBCOMM) into #galSky (made here, beside
 *  #galText); the radio chips — a sky plot is about an AERIAL — appear when 2+ radios hold dots, and it opens on THIS radio
 *  (its /r/<id>) when it is one of them. DOWNLOAD saves the server's own PNG of the same view. */
let galSkyRadio: string | null = null;   // null = not chosen yet: this radio when it is a choice
let galSkyMode: SkyMode = 'auto';          // ★★★ beta94 AUTO / TRACKS / HEATMAP
let galSkyScope: SkyScope = 'all';         // ★★ 12-16 MOST RECENT / ALL — never saved
let galSkySel: SkySel = SKY_SEL_ALL;         // ★★★ b100 every source by default; the chips narrow it
let galSkySeq = 0;
function galSkyEl(): HTMLElement {
  let el = document.getElementById('galSky');
  if (!el) {
    el = document.createElement('div'); el.id = 'galSky'; el.hidden = true;
    $('galWrap').parentElement!.insertBefore(el, $('galWrap'));
    const st = document.createElement('style');
    st.textContent = `#galSky svg{display:block;width:100%;max-width:420px;height:auto;margin:6px auto;color:var(--btn-text,#ddd)}`
      + `#galSky .galSkyLeg{display:flex;flex-wrap:wrap;justify-content:center;gap:2px 12px;font-size:12px;color:var(--text-dim)}`
      + `#galSky .galSkyLeg i{display:inline-block;width:10px;height:10px;border-radius:50%;margin-right:4px;vertical-align:-1px}`
      + `#galSky .galSkySum{text-align:center;margin-top:4px}`
      + `#galSky .sky-modes{display:flex;justify-content:center;gap:6px;margin:4px 0}`
      + `#galSky .sky-modes .btn{font-size:12px;padding:2px 10px;min-height:0}`
      + `#galSky .sky-srcleg{font:11px system-ui,sans-serif;opacity:.75;text-align:center;line-height:1.35;margin-top:2px}`;
    document.head.appendChild(st);
  }
  return el;
}
async function openGallerySky() {
  const el = galSkyEl();
  const seq = ++galSkySeq;
  $('galList').hidden = true; $('galFilter').hidden = true; $('galRadio').hidden = true; $('galRange').hidden = true; $('galDx').hidden = true; $('galQf').hidden = true; $('galQHelp').hidden = true; $('galPager').hidden = true; $('galView').hidden = false;
  $('galAdmin').hidden = true; $('galDel').hidden = true; galViewing = false;   // ★★★ b101 the sky plot is not an item
  $('galCap').hidden = true; $('galCapStrip').hidden = true; $('galCapAct').hidden = true; $('galImgWrap').classList.remove('strip', 'act'); $('galDlStrip').hidden = true;   // ★★ beta98
  $('galText').hidden = true; ($('galImg') as HTMLImageElement).hidden = true; $('galRot').hidden = true; galRotNow = 0; galAlignHide(); galTlmSeq++; if (document.getElementById('galCharts')) galChartsEl().hidden = true;
  galMeshHide();
  galTrReset();
  galOutlineHide();   // ★★ b100 a METEOR picture's map outline (and its MAP OUTLINE switch) never stays over the sky plot
  $('galViewMeta').textContent = 'SKY PLOT · ' + (galSkySel.kind === 'all' ? 'EVERY SATELLITE' : galSkySel.kind.toUpperCase());
  el.hidden = false;
  el.innerHTML = '<div class="hint">Loading…</div>';
  const mine = skyRadioFromBase(H.basePath);
  const pick = galSkyRadio ?? mine;
  let d: SkyPlotData | null = null, err = '';
  try {
    const r = await fetch(galUrl(skyPlotQuery(skySelKind(galSkySel), pick, 0, 0, false, 'auto', false, { band: galSkySel.band })), { cache: 'no-store' });
    const j = await r.json().catch(() => null);
    d = parseSkyPlotJson(j);
    if (!d) err = String((j as any)?.error || 'The sky plot could not be read.');
  } catch { err = 'Could not reach the server.'; }
  if (seq !== galSkySeq) return;
  // ★ the chips: this radio first time when it is one of them; a pick no longer offered → every radio
  const ok = (id: string) => !!d?.radios && d.radios.some((x) => x.id === id);
  if (d && pick && !ok(pick) && d.radios) { galSkyRadio = ''; void openGallerySky(); return; }
  // ★★★ b100 a source / band chip the store no longer holds → every source
  if (d && d.sources.length) { const v = skySelValid(galSkySel, d.sources); if (v.kind !== galSkySel.kind || v.band !== galSkySel.band) { galSkySel = v; void openGallerySky(); return; } }
  const shown = d?.radios ? pick : '';
  const dl = $('galDl') as HTMLAnchorElement;
  const png = galUrl(skyPlotQuery(skySelKind(galSkySel), pick, 0, 0, true, galSkyMode, false, { band: galSkySel.band }));
  dl.href = png + (png.includes('?') ? '&' : '?') + 'download=1'; dl.download = GALLERY_SKY_NAME;
  el.innerHTML = '';
  if (!d) { const h = document.createElement('div'); h.className = 'hint'; h.textContent = err; el.appendChild(h); return; }
  if (d.radios) {
    const row = document.createElement('div'); row.className = 'btnRow'; row.setAttribute('role', 'group'); row.setAttribute('aria-label', "Sky plot: which radio's aerial");
    const mk = (id: string, label: string) => {
      const b = document.createElement('button'); b.className = 'btn' + (shown === id ? ' on' : ''); b.textContent = label;
      b.setAttribute('aria-pressed', shown === id ? 'true' : 'false');
      b.title = id ? `Where ${label.split(' · ')[0]}'s aerial hears` : 'Every radio on this server — meaningful only when they share an aerial';
      b.onclick = () => { galSkyRadio = id; void openGallerySky(); };
      row.appendChild(b);
    };
    mk('', 'ALL RADIOS');
    for (const c of d.radios) mk(c.id, radioChipLabel(c));
    el.appendChild(row);
  }
  const fig = document.createElement('div');
  const now = Date.now() / 1000;
  const svg = skyPlotSvg(skySceneFor(galSkyMode, d.cells, d.dots, now, 300, 6000, 0, galSkyScope), 'Sky plot: where this aerial hears the satellites');
  // ★★ 12-16 MOST RECENT: the download is the picture shown (the server's PNG is the whole history) — this pass's SVG
  if (galSkyScope === 'pass') { dl.href = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(svg.replace('<svg ', '<svg style="color:#ddd;background:#000" ')); dl.download = GALLERY_SKY_NAME.replace(/\.png$/i, '') + '-recent-pass.svg'; }
  fig.innerHTML = svg
    + (d.dots.length ? skyScopesHtml(galSkyScope, true) : '')   // ★★ 12-16 MOST RECENT / ALL (Stuart, after Mac Ha)
    + (d.cells && galSkyScope === 'all' ? skyModesHtml(galSkyMode) : '')
    + skySourceChipsHtml(d.sources, galSkySel)   // ★★★ b100 ALL · ORBCOMM · METEOR · FUNCUBE … (only what the store holds)
    + `<div class="galSkyLeg">${SKY_LEGEND.map((k) => `<span><i style="background:${k.css}"></i>${k.label.replace(/[<>&]/g, '')}</span>`).join('')}</div>`
    + skyLegendSourcesHtml(d.sources, galSkySel);
  fig.onclick = (e) => {
    const b = (e.target as HTMLElement).closest('button[data-act]') as HTMLButtonElement | null;
    if (!b) return;
    if (b.dataset.act === 'skymode') { galSkyMode = skyModeOf(b.dataset.v); void openGallerySky(); }
    else if (b.dataset.act === 'skyscope') { galSkyScope = skyScopeOf(b.dataset.v); void openGallerySky(); }
    else if (b.dataset.act === 'skysrc') { galSkySel = skySelWith(galSkySel, 'kind', b.dataset.k); void openGallerySky(); }
    else if (b.dataset.act === 'skyband') { galSkySel = skySelWith(galSkySel, 'band', b.dataset.b); void openGallerySky(); }
  };
  el.appendChild(fig);
  const sum = document.createElement('div'); sum.className = 'hint galSkySum';
  sum.textContent = [skySummaryFor(galSkyMode, d.cells, d.dots, now, d.truncated, 0, galSkyScope, true) || 'No dots for this radio yet.', skySourcesLine(d.dots)].filter(Boolean).join(' · ');
  el.appendChild(sum);
  const what = document.createElement('div'); what.className = 'hint';
  what.textContent = SKY_PLOT_WHAT + (d.radios && !shown ? ' Every radio together is only meaningful when they share an aerial.' : '');
  el.appendChild(what);
}
function galWhen(t: number): string {
  const d = new Date(t * 1000);
  const p2 = (n: number) => String(n).padStart(2, '0');
  return `${d.getUTCFullYear()}-${p2(d.getUTCMonth() + 1)}-${p2(d.getUTCDate())} ${p2(d.getUTCHours())}:${p2(d.getUTCMinutes())} UTC`;
}
function galFreq(hz: number): string { return hz < 30e6 ? `${(hz / 1e3).toFixed(1)} kHz` : `${(hz / 1e6).toFixed(4)} MHz`; }
// ★ V12 2026-10-25: who an item came from — galleryOrigin.ts (an ISM day can be "both"), the app's rule too.
const galOriginTag = galleryOriginTag, galOriginWords = galleryOriginWords;
/** ★★ V12 beta 4 — PAGES (galleryPager.ts): 25 a page, newest first, the pager at the bottom; the filter kept across
 *  pages and page 1 on a filter change; BACK from an item returns to the same page AND scroll, with the item's row
 *  focused again (keyboard, D-pad and controller land where they left). An older server without pages answers with no
 *  "total": then the list is its newest 300, as before, and no pager is drawn. */
let galPage = 1;
/** ★ V12 2026-11-04 the last page count the server gave — the pager survives an empty page or a failed request (Stuart:
 *  "trying to go back pages … the page buttons disappeared"): one dropped fetch must never strand the list without them. */
let galPages = 1;
let galScroll = 0;
let galOpenedRow = -1;
/** ★ 12-15 the newest renderGallery call: an older one whose answer arrives later (a chip pressed while the first list was
 *  still loading) draws nothing — it used to paint ALL's rows under a lit MESH key (test-web-mesh-gallery, 1 run in 3). */
let galRenderSeq = 0;
async function renderGallery(page = galPage) {
  const seq = ++galRenderSeq;
  pskrKeyCheck();   // ★★ 12-10 the PSK REPORTER key, only while reporting is on
  if (galKind === PSKR_KIND) { await renderPskr(); return; }
  pskrSeq++; pskrRateEnd();
  if (galKind === AM_KIND && galSumOk) { await renderAmateur(); return; }   // ★★ 12-10
  amSeq++; amLiveEnd();
  const host = $('galList');
  const note = $('galNote');
  const pager = $('galPager');
  $('galView').hidden = true; host.hidden = false; $('galFilter').hidden = false;
  host.innerHTML = '<div class="sres"><span class="n">Loading…</span></div>';
  pager.hidden = true;
  try {
    let r = await fetch(galUrl(`/vibeserver/gallery.json?${galleryPageQuery(page, galKind)}${radioQuery(galRadio)}${galleryRangeQuery(galRange)}`
      + (galQfOk ? qualityQuery(galQf, galComplete, galNoLoss) : '') + galViewQ() + '&nosum=1'), { cache: 'no-store' });
    type GJ = { items?: GalleryItem[]; enabled?: boolean; error?: string; count?: number; usedBytes?: number; total?: number; kinds?: GalleryKinds;
                radios?: LogRadio[]; since?: number; qf?: boolean; dxMax?: number; find?: boolean; rot?: boolean; al?: boolean; sum?: boolean; snrSort?: boolean };
    let j = await r.json() as GJ;
    if (seq !== galRenderSeq) return;   // ★ a newer call owns the list
    {   // ★★ 12-10 a server that leaves the spot summary cards out (?nosum=1) shows them as AMATEUR SPOTS' history instead
      galSumOk = r.ok && j.sum === true;
    }
    galViewing = false; $('galDel').hidden = true;
    renderGalRange(r.ok && galleryKnowsRange(j));
    galRotServer = r.ok && j.rot === true;   // ★★ b101 this server turns pictures (?rot=)
    galAlServer = r.ok && j.al === true;     // ★★ b101 …and shifts / straightens a WEFAX chart (?shift=&slant=)
    {   // ★★ beta98 the quality keys — only for a server that knows them; the first answer tells us, then the page is re-asked
      const ok = r.ok && j.qf === true;
      const was = galQfOk;
      renderGalQf(ok);
      if (ok && !was && (galQf || galComplete || galNoLoss)) { void renderGallery(page); return; }
    }
    {   // ★★ b101 the DX key and the search — only what this server knows; DX that is no longer offered is let go
      const dxOk = r.ok && galleryDxShown(j), findOk = r.ok && galleryKnowsFind(j);
      const was = galViewQ();
      if (!dxOk && r.ok) { galDxOn = false; galFar = false; }
      if (r.ok) galSnrOk = galleryKnowsSnrSort(j);   // ★★ 12-13 the NEWEST | STRONGEST key, only where the server orders by signal
      renderGalDx(dxOk, findOk);
      if (galViewQ() !== was) { void renderGallery(1); return; }
    }
    if (galSumOk && galKind === AM_KIND) { void renderGallery(1); return; }   // ★★ 12-10 AMATEUR SPOTS (the keys above are known now)
    {   // ★ beta92 the radio chips: only with items from 2+ radios; a pick no longer offered falls back to ALL
      const choices = logRadioChoices(j.radios);
      const kept = keepRadioPick(galRadio, choices);
      if (kept !== galRadio) { galRadio = kept; void renderGallery(1); return; }
      renderGalRadioRow(choices);
    }
    if (r.ok && !j.error) {   // ★★ b101 only the kind keys this server has; a pick a clean-up emptied falls back to ALL
      const ks = galleryKindsOf(j.kinds);
      const kk = galleryKindKeep(galKind, ks, galSumOk);
      galKindsPaint(ks, kk);
      if (kk !== galKind) { galKind = kk; galPage = 1; galScroll = 0; galOpenedRow = -1; void renderGallery(1); return; }
    }
    // ★★ b101 LIVE NOW at the top of the first page — only a server that streams them ("live":true); none, nothing drawn
    liveBind();
    galLiveOk = r.ok && !j.error && galleryKnowsLive(j);
    if (galLiveOk && page === 1) void liveRowsInsert((row) => openLive(row)); else liveListStop();
    let paged = typeof j.total === 'number';
    if (r.ok && !j.error && !paged) {   // ★ an older server: its newest 300, no pages
      r = await fetch(galUrl(`/vibeserver/gallery.json?limit=300${galKind ? `&kind=${galKind}` : ''}`), { cache: 'no-store' });
      j = await r.json() as GJ;
      if (seq !== galRenderSeq) return;
    }
    const pages = paged ? galleryPageCount(j.total!) : 1;
    galPages = pages;
    if (paged && page > pages && j.total! > 0) { void renderGallery(pages); return; }   // ★ the gallery shrank under us
    galPage = paged ? galleryClampPage(page, pages) : 1;
    host.innerHTML = '';
    {   // ★★★ b101 the clean-up: a new filter is a new set of rows — what was ticked under the old one is let go
      const fk = galFilterQuery();
      if (fk !== galSelFilter) { galSelFilter = fk; galSel.clear(); galAdminMsg(''); }
      galShownTotal = r.ok && !j.error ? (typeof j.total === 'number' ? j.total : (j.items || []).length) : 0;
      galAdminPaint();
    }
    if (!r.ok || j.error) {
      host.innerHTML = ''; note.textContent = j.error || 'This server has no gallery.';
      if (galPages > 1 && r.status !== 404) renderGalleryPager(galPages);   // ★ a failed page keeps the pager (retry / go back)
      return;
    }
    // ★ V12 a METEOR pass's map outline is data for its pictures, never a row of its own (lrptOutline.ts)
    const items = (j.items || []).filter((it) => !isOutlineItem(it));
    // ★★ The footer counts what is SHOWN (galleryPager.ts galleryFooter): the filter's kind, then the whole gallery.
    const chip = galKind ? $('galFilter').querySelector(`[data-kind="${galKind}"]`) : null;
    note.textContent = j.enabled === false ? 'This server keeps no gallery.'
      : galleryViewFooter(j.total, galView(), galDxOk, galFindOk,
                          galleryRangeFooter(galSumOk ? galleryLessSums(j) : j, galKind, galKindWord(chip) || galKind, galRange, formatSize, items.length));
    /* ★★★ beta94 the sky plot's row is a function now: an owner whose unattended ORBCOMM monitoring has filled the plot
     *  before anything else reached the gallery saw "Nothing decoded yet" and no way to the plot. */
    const skyRow = () => {
      /* ★★ 2026-11-24 THE SKY PLOT — a standing row on the first page of ALL and ORBCOMM once the server holds dots (an older
       *  server, or none yet: no row). VIEW opens the dome (openGallerySky). */
      if ((galKind === '' || galKind === 'orbcomm' || galKind === 'lrpt' || galKind === 'fctlm') && galPage === 1) {   // ★★★ b100 Meteor + FUNcube feed it too
        const kindAt = galKind;
        void fetch(galUrl(skyPlotQuery('all')), { cache: 'no-store' })   // ★★★ b100 every bird's
          .then((r) => (r.ok ? r.json() : null)).then((j) => {
            const d = parseSkyPlotJson(j);
            if (!d || !d.dots.length || host.querySelector('.galSky') || galKind !== kindAt || galPage !== 1 || !$('galView').hidden) return;
            const row = document.createElement('div'); row.className = 'sres galSky'; row.tabIndex = 0; row.setAttribute('role', 'button');
            const f = document.createElement('span'); f.className = 'f'; f.textContent = 'SKY PLOT';
            const n = document.createElement('span'); n.className = 'n';
            n.appendChild(document.createTextNode(`${skySourcesLine(d.dots) || (d.kind === 'all' ? 'EVERY SATELLITE' : 'ORBCOMM')} · ${skySummaryFor('auto', d.cells, d.dots, Date.now() / 1000, d.truncated)}`));
            n.appendChild(document.createElement('br'));
            const src = document.createElement('span'); src.className = 'src';
            src.textContent = 'Where this server’s aerials hear the satellites, by SNR — grey where tracked but nothing decoded';
            n.appendChild(src);
            const go = () => { galScroll = $('galleryPanel').scrollTop; galOpenedRow = -1; void openGallerySky(); };
            const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.textContent = 'VIEW';
            mb.title = 'The sky plot'; mb.setAttribute('aria-label', 'Open the ORBCOMM sky plot');
            mb.onclick = (e) => { e.stopPropagation(); go(); };
            mb.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') e.stopPropagation(); };
            row.onclick = go;
            row.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); go(); } };
            row.appendChild(f); row.appendChild(n); row.appendChild(mb);
            host.insertBefore(row, host.firstChild);
          }).catch(() => {});
      }
    };
    if (!items.length) {
      const row = document.createElement('div'); row.className = 'sres';
      const n = document.createElement('span'); n.className = 'n';
      const rangeWords = j.since ? galleryRangePhrase(galRange) : '';
      const viewWords = galleryViewEmpty(galView(), galDxOk, galFindOk);   // ★★ b101 "Nothing DX ≥ 2,000 km here…"
      n.textContent = viewWords || rangeWords ? viewWords || `Nothing ${galKind ? 'from this decoder ' : ''}kept ${rangeWords} — try a longer range.`
        : galKind ? 'Nothing from this decoder yet.' : 'Nothing decoded yet — background decoding fills this while nobody listens.';
      row.appendChild(n); host.appendChild(row);
      skyRow();   // ★★★ beta94 the sky plot can be there when nothing else is
      if (paged && pages > 1) renderGalleryPager(pages);   // ★ an emptied page still offers the way back
      return;
    }
    items.forEach((it, idx) => {
      const row = document.createElement('div'); row.className = 'sres';
      // ★ V12 DSC: a distress or urgency item is coloured as the DSC box colours it.
      if (typeof it.lv === 'number' && it.lv >= 2) row.classList.add(it.lv >= 3 ? 'galDistress' : 'galUrgency');
      // ★ beta88 a routine / safety call that sent a position: its own item, coloured as its map pin (DSC_PIN_COLOURS)
      else if (it.k === 'dsc' && typeof it.lv === 'number' && typeof it.plat === 'number') row.classList.add(it.lv === 1 ? 'galSafety' : 'galRoutine');
      // ★ A focusable row: Tab / arrows / D-pad reach it, Enter or the controller's A opens it.
      row.tabIndex = 0; row.setAttribute('role', 'button');
      const f = document.createElement('span'); f.className = 'f'; f.textContent = galFreq(it.hz);
      const n = document.createElement('span'); n.className = 'n';
      // ★★ b98 an hourly mesh log: its network's glyph, and its hour in THIS viewer's time ("MeshCore public · 14:00–15:00 · 37 messages")
      if (isMeshLog(it)) { const g = document.createElement('span'); addModeIcon(g, meshNetIconId(meshNetOf(it))); n.appendChild(g); }
      n.appendChild(document.createTextNode(isMeshLog(it) ? meshLogTitle(it, Date.now() / 1000) : galleryTitleText(it.title, it.dx) || it.k.toUpperCase()));   // ★★ 12-04 one distance: the badge's
      const tag = (t: string) => { const s = document.createElement('span'); s.className = 'tag'; s.textContent = t; n.appendChild(s); };
      // ★★ beta98 (Stuart 11-28) the ORIGIN badge and the SNR chip side by side — how it was decoded and how good the signal
      //    was, read together; ⚠ when capture was lost on OUR side. No record: the badge alone (never a fake value)
      tag(galOriginTag(it));
      { const c = galleryDistChip(it.dx, galDxKm);   // ★★ 12-04 the distance once: the DX badge past the threshold, else a plain chip
        if (c?.dx) { const s = document.createElement('span'); s.className = 'dxTag'; s.textContent = c.text; n.appendChild(s); }
        else if (c) tag(c.text); }
      if (isMeshLog(it) && meshIsLive(it, Date.now() / 1000)) tag('THIS HOUR');
      { const ch = capChipEl(captureOf(it)); if (ch) n.appendChild(ch); }
      if (it.partial) tag('PARTIAL');
      n.appendChild(document.createElement('br'));
      const src = document.createElement('span'); src.className = 'src';
      // ★ only the parts an item has (an ISM day has no demodulator)
      // ★ beta92 an item two or more radios heard (FUNcube's shared day log) says so, by their names
      src.textContent = [galWhen(it.t), (it.m || '').toUpperCase(), it.d, it.p, heardByText(it.ri, galRadios) || it.r, formatSize(it.bytes)]
        .filter((x) => !!x).join(' · ');
      n.appendChild(src);
      // ★★ beta96 a NAVTEX message's SNR timeline, thin, under its line (an older record: none)
      if (it.k === 'navtex') {
        const q = snrOfItem(it);
        if (q) { const b = document.createElement('span'); b.className = 'snrBar galSnr'; snrHBar(b, q); n.appendChild(b);
                 src.textContent += ` · ${navtexSnrLine(q)}`; }
      }
      row.appendChild(f); row.appendChild(n);
      // ★ A position the item is about (a DSC distress call): MAP, on this server's own map.
      // ★★★ beta96 the landing's gallery (galStandalone): no MAP keys — each opens a live map behind a radio
      if (!H.standalone() && typeof it.plat === 'number' && typeof it.plon === 'number' && Math.abs(it.plat) <= 90 && Math.abs(it.plon) <= 180) {
        const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.textContent = 'MAP';
        mb.title = 'Show the position this call sent';
        // ★ V12 2026-11-02: on the SHIPPING MAP, DSC first, on this call (beside the ships and the NAVTEX layers)
        mb.onclick = (e) => { e.stopPropagation(); void navMapOpen('dsc', `d:g:${it.f}`); };
        row.appendChild(mb);
      }
      // ★ V12 2026-11-02 an AIS day (its log or its card): MAP opens the SHIPPING MAP with the ships first
      if (it.k === 'ais' && !H.standalone()) {
        const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.textContent = 'MAP';
        mb.title = 'The ships, on the AVIATION & MARITIME map'; mb.setAttribute('aria-label', 'Show the ships on the aviation and maritime map');
        mb.onclick = (e) => { e.stopPropagation(); void navMapOpen('ships'); };
        mb.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') e.stopPropagation(); };
        row.appendChild(mb);
      }
      // ★★ V12 beta90 a digital-spots / CW / PSK / RTTY summary card: MAP opens the DIGI MODES MAP — every station kept, by
      //    window (the card's own hour is inside 24 H; an older card's day is inside 7 D / 30 D)
      if (!H.standalone() && (it.k === 'ft8' || it.k === 'cw' || it.k === 'psk' || it.k === 'rttyskim')) {
        const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.textContent = 'MAP';
        const w = digiGalItemWindow(it.t, Date.now() / 1000);
        mb.title = 'The stations heard, on the DIGI MODES MAP'; mb.setAttribute('aria-label', `Show the stations heard on the digi modes map: ${it.title}`);
        mb.onclick = (e) => { e.stopPropagation(); openDigiModesMap({ layer: 'spots', window: w }); };
        mb.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') e.stopPropagation(); };
        row.appendChild(mb);
      }
      // ★ V12 a day's "stations received" (LoRa / MeshCore nodes with positions): MAP, on the ISM map
      if (ismIsNodeCard(it) && !H.standalone()) {
        const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.textContent = 'MAP';
        mb.title = 'Every node this card holds, on the map'; mb.setAttribute('aria-label', `Show the nodes heard on the map: ${it.title}`);
        mb.onclick = (e) => { e.stopPropagation(); void ismGalMapOpen(it); };
        mb.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') e.stopPropagation(); };
        row.appendChild(mb);
      }
      // ★★★ b101 in SELECT (admin only) a press ticks the row instead of opening it
      row.dataset.f = it.f;
      const open = () => {
        if (galSelecting && H.admin()) { galToggle(it.f); return; }
        galScroll = $('galleryPanel').scrollTop; galOpenedRow = idx; void openGalleryItem(it);
      };
      row.onclick = open;
      row.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); open(); } };
      host.appendChild(row);
    });
    galTicksPaint();
    /* ★★ V12 2026-11-01 THE NAVTEX MAP in the gallery (Nick's 24/7 background NAVTEX): on the first page of ALL or
     *  NAVTEX, a standing row "NAVTEX · stations received" with MAP — every station in the gallery's NAVTEX messages. */
    if ((galKind === '' || galKind === 'navtex') && galPage === 1 && !H.standalone()) {
      void navFetch('all').then((nr) => {
        if (!nr || !nr.stations.length || host.querySelector('.galNav')) return;
        const row = document.createElement('div'); row.className = 'sres galNav'; row.tabIndex = 0; row.setAttribute('role', 'button');
        const f = document.createElement('span'); f.className = 'f'; f.textContent = 'NAVTEX';
        const n = document.createElement('span'); n.className = 'n';
        n.appendChild(document.createTextNode(navGalSummary(nr) || ''));   // ★★ 12-14 src/services/navtexMap.ts — the app says the same
        n.appendChild(document.createElement('br'));
        const src = document.createElement('span'); src.className = 'src';
        src.textContent = NAV_GAL_WORDS;
        n.appendChild(src);
        const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.textContent = 'MAP';
        mb.title = 'The NAVTEX stations received, on the AVIATION & MARITIME map'; mb.setAttribute('aria-label', 'NAVTEX stations received, on the aviation and maritime map');
        mb.onclick = (e) => { e.stopPropagation(); void navMapOpen(); };
        row.onclick = () => void navMapOpen();
        row.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); void navMapOpen(); } };
        row.appendChild(f); row.appendChild(n); row.appendChild(mb);
        host.insertBefore(row, host.firstChild);
      });
    }
    /* ★★★ V12 beta90 THE DIGI MODES MAP in the gallery — a standing row on the first page of ALL and of the spots kinds:
     *  every station this server's station store holds (background decoding and every listener), MAP opens it. Drawn
     *  only when the store answers with a station (an older server, or one that heard nothing: no row). */
    if ((galKind === '' || galKind === 'ft8' || galKind === 'cw' || galKind === 'psk' || galKind === 'rttyskim') && galPage === 1 && !H.standalone()) {
      const kindAt = galKind;
      galDigiRow((row) => {
        if (host.querySelector('.galDigi') || galKind !== kindAt || galPage !== 1 || !$('galView').hidden) return;
        host.insertBefore(row, host.firstChild);
      });
    }
    skyRow();   // ★★ the sky plot's standing row (below — beta94: also when the gallery is otherwise empty)
    /* ★★ beta88 THE DSC CALLS WITH A POSITION (Stuart, 2026-11-20: "i have no map button to view them from the gallery on
     *  the pi500") — NAVTEX's standing row's shape, on the first page of ALL or DSC: MAP opens the SHIPPING MAP, DSC first.
     *  Drawn only when the gallery holds a pinned DSC call (dscGalSummary; no dead control). */
    if ((galKind === '' || galKind === 'dsc') && galPage === 1 && !H.standalone()) {
      const kindAt = galKind;
      void dscGalFetch().then((pins) => {
        const words = dscGalSummary(pins);
        // ★ a filter or page changed while it was asked: not this listing's row
        if (!words || host.querySelector('.galDsc') || galKind !== kindAt || galPage !== 1 || !$('galView').hidden) return;
        const row = document.createElement('div'); row.className = 'sres galDsc'; row.tabIndex = 0; row.setAttribute('role', 'button');
        const f = document.createElement('span'); f.className = 'f'; f.textContent = 'DSC';
        const n = document.createElement('span'); n.className = 'n';
        n.appendChild(document.createTextNode(words));
        n.appendChild(document.createElement('br'));
        const src = document.createElement('span'); src.className = 'src'; src.textContent = DSC_GAL_WORDS;
        n.appendChild(src);
        const mb = document.createElement('button'); mb.className = 'btn galMap'; mb.id = 'galDscMap'; mb.textContent = 'MAP';
        mb.title = 'The DSC calls with a position, on the AVIATION & MARITIME map'; mb.setAttribute('aria-label', 'DSC calls with a position, on the aviation and maritime map');
        mb.onclick = (e) => { e.stopPropagation(); void navMapOpen('dsc'); };
        mb.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') e.stopPropagation(); };
        row.onclick = () => void navMapOpen('dsc');
        row.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); void navMapOpen('dsc'); } };
        row.appendChild(f); row.appendChild(n); row.appendChild(mb);
        host.insertBefore(row, host.firstChild);
      });
    }
    if (paged && pages > 1) renderGalleryPager(pages);
  } catch {
    if (seq !== galRenderSeq) return;
    host.innerHTML = '';
    // ★ A dropped request on a gallery we have already paged is not "no gallery": say so and keep the pager.
    if (galPages > 1) { note.textContent = 'That page did not load — try again, or pick another page.'; renderGalleryPager(galPages); }
    else note.textContent = 'This server has no gallery (it may need updating).';
  }
}
/** "‹ Newer · 1 … 6 7 8 … 14 · Older ›" and "Page 7 of 14" — buttons, so every input reaches them. */
function renderGalleryPager(pages: number) {
  const pager = $('galPager');
  pager.innerHTML = '';
  const go = (p: number) => { galScroll = 0; galOpenedRow = -1; void renderGallery(p).then(() => { $('galleryPanel').scrollTop = 0; }); };
  const btn = (label: string, p: number, on = false, aria = '') => {
    const b = document.createElement('button'); b.className = 'btn' + (on ? ' on' : ''); b.textContent = label;
    if (aria) b.setAttribute('aria-label', aria);
    if (on) b.setAttribute('aria-current', 'page');
    b.disabled = p < 1 || p > pages;
    b.onclick = () => go(p);
    pager.appendChild(b);
  };
  btn('‹ Newer', galPage - 1, false, 'Newer page');
  for (const sl of galleryPagerSlots(galPage, pages)) {
    if (sl === 'gap') { const g = document.createElement('span'); g.className = 'gap'; g.textContent = '…'; pager.appendChild(g); }
    else btn(String(sl), sl, sl === galPage, `Page ${sl}`);
  }
  btn('Older ›', galPage + 1, false, 'Older page');
  const lab = document.createElement('span'); lab.className = 'lab'; lab.textContent = galleryPageLabel(galPage, pages);
  pager.appendChild(lab);
  pager.hidden = false;
}
/** ★ BACK: the list as it was — same page, same scroll, the row that was opened focused — no reload. */
/* ★★ b98 THE HOURLY MESH LOG (vibe_mesh_gallery.h; src/utils/meshLog.ts the rules, meshLogDom.ts the drawing): a "meshlog"
 *  item opens as its messages in #galMesh (made here, beside #galText) — the same hour's other networks joined to it (the
 *  ALL NETWORKS chip), channel chips, a search, LOCAL / UTC and the exports. DOWNLOAD still saves the server's .txt. The
 *  hour still running is read again once a minute while it stays open. */
let galMeshSeq = 0;
function galMeshEl(): HTMLElement {
  let el = document.getElementById('galMesh');
  if (!el) { el = document.createElement('div'); el.id = 'galMesh'; el.hidden = true; $('galWrap').parentElement!.insertBefore(el, $('galWrap')); }
  return el;
}
function galMeshHide() { galMeshSeq++; const el = document.getElementById('galMesh'); if (el) { el.hidden = true; el.innerHTML = ''; } }
function galShowMesh(it: GalleryItem, body: string) {
  const el = galMeshEl();
  const seq = ++galMeshSeq;
  $('galText').hidden = true; el.hidden = false;
  const src = (x: GalleryItem, b: string): MeshLogSource => ({ it: x, net: meshNetOf(x), body: b });
  const repaint = meshLogView(el, src(it, body), (s) => parseMeshLog(s.body, s.it.t, s.net));
  const read = async (x: GalleryItem) => { try { const r = await fetch(galUrl(`/vibeserver/gallery/file/${encodeURIComponent(x.f)}`), { cache: 'no-store' }); return r.ok ? await r.text() : null; } catch { return null; } };
  const others = async () => {
    try {
      const r = await fetch(galUrl('/vibeserver/gallery.json?kind=meshlog&limit=60'), { cache: 'no-store' });
      const j = r.ok ? await r.json() : null;
      const list: GalleryItem[] = Array.isArray(j?.items) ? j.items : [];
      const same = sameHourItems(list.find((x) => x.f === it.f) || it, list);
      const got: MeshLogSource[] = [];
      for (const x of same) { const b = x.f === it.f && !meshIsLive(x, Date.now() / 1000) ? body : await read(x); if (b != null) got.push(src(x, b)); }
      if (seq === galMeshSeq && got.length) repaint(got);
    } catch { /* the opened item alone */ }
  };
  void others();
  // ★ the running hour grows: read again once a minute while this item stays open
  if (meshIsLive(it, Date.now() / 1000)) {
    const again = () => setTimeout(() => { if (seq !== galMeshSeq || el.hidden) return; void others().then(() => { if (meshIsLive(it, Date.now() / 1000)) again(); }); }, 60000);
    again();
  }
}
let galLiveOk = false;   // ★★ b101 this server streams LIVE NOW (gallery.json "live":true) — BACK reads it again
function galleryBack() {
  liveClose();   // ★★ b101 a live view's socket closes with BACK
  liveListShow(true);
  galMeshHide();
  passRecordHide();   // ★★ beta98 the pass record goes with BACK
  if (!$('galList').childElementCount) { void renderGallery(); return; }
  $('galView').hidden = true; $('galList').hidden = false; $('galFilter').hidden = false;
  galSkySeq++; if (document.getElementById('galSky')) galSkyEl().hidden = true;   // ★★ 2026-11-24 the sky plot view goes with BACK
  $('galRadio').hidden = !galRadios; $('galRange').hidden = !galRangeOk; $('galDx').hidden = !galDxOk && !galFindOk; $('galQf').hidden = !galQfOk; $('galQHelp').hidden = !galQfOk;   // ★ beta92 the filters back with the list
  galViewing = false; $('galDel').hidden = true; galAdminPaint();   // ★★★ b101 the clean-up bar comes back with the list
  $('galPager').hidden = $('galPager').childElementCount === 0;
  /* ★★ (Stuart 12-04: "the gallery never updates unless i exit and enter again") the LIVE NOW reader stops while an item is
   *  open (it reads only while the list shows) — BACK starts it again at once: rows that finished meanwhile reload page 1. */
  if (galLiveOk && galPage === 1) void liveRowsInsert((row) => openLive(row));
  $('galleryPanel').scrollTop = galScroll;
  const row = $('galList').children[galOpenedRow] as HTMLElement | undefined;
  row?.focus({ preventScroll: true });
}
async function openGalleryItem(it: GalleryItem) {
  liveClose();   // ★★ b101 (a live view that has just been saved opens here)
  liveListShow(false);
  galRotNow = 0;   // ★★ b101 until galRotPaint reads this item's own turn
  galAlignHide();  // ★★ b101 …and galAlignPaint this chart's own shift + slant
  const base = galUrl(`/vibeserver/gallery/file/${encodeURIComponent(it.f)}`);
  if (galleryAlignOk(it, { al: galAlServer })) galAlNow = galleryAlignOf(galAligns, it.f);
  const url = galleryAlignUrl(base, galAlNow);   // ★★ b101 shown, zoomed and downloaded as shifted
  ($('galDl') as HTMLAnchorElement).href = url + (url.includes('?') ? '&' : '?') + 'download=1';
  ($('galDl') as HTMLAnchorElement).download = it.dn || it.f;   // ★ "ISM 433.92 2026-10-25.txt" where the item names one
  $('galViewMeta').textContent = `${isMeshLog(it) ? meshLogTitle(it, Date.now() / 1000, true) : galleryTitleText(it.title, it.dx)} · ${galFreq(it.hz)}${it.m ? ` ${it.m.toUpperCase()}` : ''} · ${galWhen(it.t)}`
    + ` · ${galOriginWords(it)}`;
  { const c = galleryDistChip(it.dx, galDxKm);   // ★★ 12-04 the distance in the item view too: DX badge, else a plain chip
    if (c) { const s = document.createElement('span'); s.className = c.dx ? 'dxTag' : 'distTag'; s.textContent = c.text; $('galViewMeta').appendChild(s); } }
  galMeshHide();
  $('galList').hidden = true; $('galFilter').hidden = true; $('galRadio').hidden = true; $('galRange').hidden = true; $('galDx').hidden = true; $('galQf').hidden = true; $('galQHelp').hidden = true; $('galPager').hidden = true; $('galView').hidden = false;
  // ★★★ b101 the owner's DELETE for this item (admin only)
  $('galAdmin').hidden = true; galViewing = true;
  { const del = $('galDel') as HTMLButtonElement; del.hidden = !H.admin(); del.disabled = false; del.onclick = () => void galDeleteOne(it); }
  $('galleryPanel').scrollTop = 0;
  $('galBack').focus({ preventScroll: true });
  galTrReset();
  // ★ A chart or a picture is shown as itself; the browser fetches it (same origin, the same read auth).
  const img = $('galImg') as HTMLImageElement;
  galOutlineSetup(it, url);
  // ★★ beta98 the pass record (a METEOR pass's signal timeline + constellation snapshots), when the item names one
  passRecordSetup(it as { hl?: unknown }, (n) => fetch(galUrl(`/vibeserver/gallery/file/${encodeURIComponent(n)}`), { cache: 'no-store' }).then((r) => (r.ok ? r.text() : null)));
  galQualSetup(null, null);
  galCapSetup(it, url);   // ★★ beta98 the verdict, the details, the strip beside a picture, DOWNLOAD WITH STRIP
  if (/\.(png|jpg)$/i.test(it.f)) {   // ★ V12 balloons: SSDV pictures are JPEGs
    galSkySeq++; if (document.getElementById('galSky')) galSkyEl().hidden = true;   // ★★ 2026-11-24
    $('galText').hidden = true; img.hidden = false;
    galRotPaint(it, url);   // ★★ b101 the picture as this browser last turned it (sets its src)
    galAlignPaint(it, base);   // ★★ b101 SHIFT + SLANT on a WEFAX chart
    galTlmSeq++; if (document.getElementById('galCharts')) galChartsEl().hidden = true;
    return;
  }
  img.hidden = true; img.removeAttribute('src'); $('galText').hidden = false;
  $('galRot').hidden = true; galRotNow = 0; galAlignHide();
  galQualSetup(it, null);
  galTlmSeq++; if (document.getElementById('galCharts')) galChartsEl().hidden = true;
  galSkySeq++; if (document.getElementById('galSky')) galSkyEl().hidden = true;   // ★★ 2026-11-24
  $('galText').textContent = 'Loading…';
  try {
    const r = await fetch(url, { cache: 'no-store' });
    const body = r.ok ? await r.text() : 'This item is no longer on the server (the gallery is full and keeps the newest).';
    // ★ beta96 a day log's kept SNRs (" · SNR 18 dB" at a line's end) drawn as the chips (AIS, APRS, ISM, ORBCOMM)
    const snrHtml = r.ok ? snrLogHtml(body, it.k) : '';
    if (snrHtml) $('galText').innerHTML = snrHtml; else $('galText').textContent = body;
    if (r.ok) galQualSetup(it, body);   // ★ beta96 NAVTEX: the quality bar and the SNR strip beside the text
    if (r.ok && it.k === 'fctlm' && /\.csv$/i.test(it.f) && galShowTlm(it, body)) return;   // ★★ beta91 charts, not a CSV wall
    if (r.ok && isMeshLog(it)) { galShowMesh(it, body); return; }   // ★★ b98 a readable list, not the raw lines
    if (r.ok) void galTranslateSetup(it, body);
  } catch { $('galText').textContent = 'Could not reach the server.'; }
}

/* ★★ beta96 a NAVTEX gallery message: the decode-quality bar and SNR timeline above it (the file's own head says the
 *  figures in words), and the strip down the left of the text — mapped from the record's slices (tl / tc) onto the file
 *  (the message text starts after its ZCZC line). An older record, or anything not NAVTEX: nothing. */
function galQualSetup(it: GalleryItem | null, body: string | null) {
  const wrap = $('galWrap'), strip = $('galStrip'), pre = $('galText');
  const q = it && it.k === 'navtex' ? snrOfItem(it) : null, split = it && it.k === 'navtex' ? splitOfItem(it) : null;
  $('galQual').hidden = !q && !split;
  qualityBar($('galQBar'), split);
  snrHBar($('galSnrBar'), q);
  const base = body ? fileTextBase(body) : -1, from = body ? fileBodyStart(body) : -1;
  const ranges = q && body && base >= 0 && from >= 0 ? snrRanges(q, base, body.length, from) : null;
  // ★ only over the file as received — TRANSLATE replaces the text, and the strip goes until ORIGINAL brings it back
  const paint = () => { if (pre.textContent === body) paintSnrStrip(wrap, strip, pre, ranges); else paintSnrStrip(wrap, strip, pre, null); };
  galQualPaint = paint;
  paint();
  watchSnrStrip(wrap, () => galQualPaint(), pre);
  if (!galQualMo && typeof MutationObserver !== 'undefined') {
    galQualMo = new MutationObserver(() => requestAnimationFrame(() => galQualPaint()));
    galQualMo.observe(pre, { childList: true, characterData: true, subtree: true });
  }
}
/* ★★ beta98 WAS IT THE SIGNAL OR US? (src/utils/captureQuality.ts) — every item: the verdict line (THE SNR chip, ⚠, the
 *  words), DETAILS (SNR avg / lowest / highest, when, the lines, what we lost and where; the SNR over time). A picture: the
 *  strip down its left, line by line, striped where we lost capture (a tap names the lines), and DOWNLOAD WITH STRIP. No
 *  record (an older server or item): nothing — never a fake value. */
function galCapSetup(it: GalleryItem, url: string) {
  const q = captureOf(it);
  const box = $('galCap'), strip = $('galCapStrip'), wrap = $('galImgWrap'), at = $('galCapAt');
  const dl = $('galDlStrip') as HTMLAnchorElement;
  box.hidden = false; at.hidden = true; at.textContent = '';   // ★ (Stuart 11-28) always: the origin badge, the chip beside it when measured
  $('galCapMore').hidden = !q; $('galCapWords').textContent = '';
  ($('galCapMore') as HTMLDetailsElement).open = false;
  const chip = $('galCapChip'); chip.textContent = '';
  { const o = document.createElement('span'); o.className = 'tag galCapOrigin'; o.textContent = galOriginTag(it); chip.appendChild(o); }
  const isPic = /\.(png|jpg)$/i.test(it.f);
  const hasStrip = !!q && isPic && !!q.strip;
  const stripShown = hasStrip && !galRotNow;   // ★★ b101 the on-screen strip is the upright picture's
  wrap.classList.toggle('strip', stripShown);
  paintStrip(strip, stripShown ? q : null, (w) => { at.textContent = w; at.hidden = false; });
  // ★★ b101 the ACTIVITY BAR beside it: where the radar canceller worked (an older item: none, or teal for the removed tracking filter)
  wrap.classList.toggle('act', paintAct($('galCapAct'), stripShown ? q : null, (w) => { at.textContent = w; at.hidden = false; }));
  dl.hidden = !(hasStrip && /\.png$/i.test(it.f));
  if (!dl.hidden) {
    dl.href = galleryRotUrl(`${url}${url.includes('?') ? '&' : '?'}download=1&strip=1`, galRotNow);
    dl.download = galleryStripName(it.dn || it.f, galRotNow);
  }
  if (!q) return;
  const c = capChipEl(q); if (c) chip.appendChild(c);
  $('galCapWords').textContent = captureVerdict(q);
  const det = $('galCapDetail'); det.textContent = '';
  for (const l of captureDetail(q)) { const d = document.createElement('div'); d.textContent = l; det.appendChild(d); }
  $('galCapHelp').textContent = CAPTURE_HELP;
  const svg = $('galCapGraph') as unknown as SVGSVGElement;
  const draw = () => paintGraph(svg, q, Math.max(160, Math.min(520, Math.round(($('galView').clientWidth || 320) - 8))));
  draw();
  ($('galCapMore') as HTMLDetailsElement).ontoggle = draw;   // ★ laid out once open (its width)
}
let galQualPaint: () => void = () => {};
let galQualMo: MutationObserver | null = null;
/* ★★ V12 METEOR LRPT's MAP OUTLINE in the gallery viewer (docs/v12/LRPT-MAP-OVERLAY.md). The picture stays the saved
 *  plain PNG; the outline (its own small item, named by the picture's "geo") is an SVG over it, shown when the viewer's
 *  MAP OUTLINE switch is ON (remembered in this browser; OFF until switched — OUTLINE_DEFAULT_ON). DOWNLOAD follows the
 *  switch: ON = the server's copy with the outline burnt in (?outline=1). No key without an outline; a pass that failed
 *  its checks says why ("gw"); a picture from before this feature shows nothing extra. */
let galOutlineSeq = 0;
let galOutlineNow: Outline | null = null;
let galOutlineUrl = '';
/** ★★ b100 (Stuart 11-29, ORBCOMM's SKY PLOT in the gallery: "not sure what this is … it looks like remnants of a meteor
 *  image" — the "40°W 35°W" lines and the MAP OUTLINE: ON key were the last METEOR picture's outline): a view that is not a
 *  picture puts the outline away, and a fetch still on its way for the old picture is dropped (the seq). */
function galOutlineHide() {
  galOutlineSeq++; galOutlineNow = null; galOutlineUrl = '';
  ($('galOutline') as HTMLButtonElement).hidden = true;
  ($('galGeo') as unknown as SVGSVGElement).setAttribute('hidden', '');
  const why = $('galOutlineWhy'); why.hidden = true; why.textContent = '';
}
function galOutlineSetup(it: GalleryItem, url: string) {
  const seq = ++galOutlineSeq;
  const key = $('galOutline') as HTMLButtonElement, svg = $('galGeo') as unknown as SVGSVGElement, why = $('galOutlineWhy');
  galOutlineNow = null; galOutlineUrl = url;
  key.hidden = true; svg.setAttribute('hidden', ''); why.hidden = true; why.textContent = '';
  const isPic = /\.png$/i.test(it.f);
  const oi = isPic ? outlineOfItem(it) : { geo: '', why: '' };
  if (oi.why && !oi.geo) { why.textContent = outlineWhyLine(oi.why); why.hidden = false; }
  if (!oi.geo) return;
  void fetch(galUrl(`/vibeserver/gallery/file/${encodeURIComponent(oi.geo)}`), { cache: 'no-store' })
    .then((r) => (r.ok ? r.text() : null)).then((t) => {
      if (seq !== galOutlineSeq || !t) return;
      const o = parseOutline(t);
      if (!o) return;
      galOutlineNow = o;
      key.hidden = false;
      galOutlinePaint();
    }).catch(() => {});
}
function galOutlinePaint() {
  const key = $('galOutline') as HTMLButtonElement, svg = $('galGeo') as unknown as SVGSVGElement, img = $('galImg') as HTMLImageElement;
  const on = outlineOn();
  key.textContent = outlineKeyLabel(on); key.setAttribute('aria-pressed', on ? 'true' : 'false');
  key.setAttribute('aria-label', outlineKeyA11y(on)); key.classList.toggle('on', on);
  ($('galDl') as HTMLAnchorElement).href = galleryRotUrl(outlineDownloadUrl(galOutlineUrl, on, !!galOutlineNow), galRotNow);   // ★★ b101 turned as shown
  if (!galOutlineNow || !on || galRotNow) { svg.setAttribute('hidden', ''); return; }   // ★★ b101 the on-screen outline is the upright picture's
  const draw = () => { if (galOutlineNow) drawOutline(svg, galOutlineNow, img.clientWidth); svg.removeAttribute('hidden'); };
  if (img.complete && img.clientWidth) draw(); else img.addEventListener('load', draw, { once: true });
}
function galOutlineToggle() {
  if (!galOutlineNow) return;
  setOutlineOn(!outlineOn());
  galOutlinePaint();
}

/* ★★ V12 TRANSLATE in the gallery viewer (2026-10-23) — the BROWSER's own on-device Translator and LanguageDetector
 *    (Chrome/Edge 138+). Where the browser has no Translator, or cannot do this pair, the key is never drawn (AGENTS.md:
 *    no dead controls). Line by line, so the layout survives; ZCZC/NNNN, figures, positions, fade markers and garbage
 *    stay as received (src/utils/galleryTranslate.ts — the app's rule). Into the browser's language; shown in place,
 *    marked MACHINE TRANSLATION, and ORIGINAL toggles back. */
let galTrSeq = 0;
function galTrReset() {
  galTrSeq++;
  $('galTr').hidden = true; $('galTr').classList.remove('on'); $('galTr').textContent = 'TRANSLATE';
  $('galTrNote').hidden = true; $('galTrNote').textContent = '';
}
async function galTranslateSetup(it: GalleryItem, body: string) {
  galTrReset();
  const seq = galTrSeq;
  await translateSetup({ kind: it.k, title: it.title, body, btn: $('galTr') as HTMLButtonElement, textEl: $('galText'), note: $('galTrNote'), alive: () => seq === galTrSeq });
}

/* ── ★★★ b101 THE OWNER'S CLEAN-UP (Mac Ha, Discord 12-03: "connect to the VibeServer without starting the radio, especially
 *  as admin … the Gallery: clean up, delete unwanted/bad Meteor images, without affecting whoever is listening or the
 *  background decoding"; Stuart: the landing page's ADMIN unlocks it).
 *  Drawn ONLY while signed in as admin (H.admin()); the server refuses everyone else (POST /vibeserver/gallery/delete,
 *  adminOkFor). Three ways, every kind alike (METEOR, WEFAX, SSTV, NAVTEX, ORBCOMM …):
 *   · DELETE on an open item;
 *   · SELECT → tick rows (across pages, while the filters stay the same) → DELETE SELECTED;
 *   · DELETE ALL SHOWN → every item the filters above show, on every page (kind, radio, range, quality): the server counts
 *     them first and the confirm says how many and how much; only those at or before that count are ever removed.
 *  ★ No radio, no listener slot, no socket: a few HTTP requests to the machine's gallery. ── */
let galSelecting = false;
const galSel = new Set<string>();
let galSelFilter = '';
let galShownTotal = 0;
let galViewing = false;
let galBusy = false;
/** The list's filters as the server's delete reads them (gallery.json's own names). */
function galFilterQuery(): string {   // ★★ b101 src/utils/galleryAdmin.ts — the app's clean-up reads the same
  return galleryFilterQuery({ kind: galKind, radio: galRadio, range: galRange, qfOk: galQfOk, qf: galQf, complete: galComplete, noLoss: galNoLoss,
                              view: galView(), dxOk: galDxOk, findOk: galFindOk }) + (galSumOk ? '&nosum=1' : '');   // ★★ 12-10 as the list shows
}
/** What the filters show, in words, for the confirm: "METEOR · last 24 hours · complete only". */
function galFilterWords(): string {
  const chip = galKind ? galKindWord($('galFilter').querySelector(`[data-kind="${galKind}"]`)) : '';
  const radio = galRadio && galRadios ? galRadios.find((r) => r.id === galRadio) : null;
  return galleryFilterWords({ kindLabel: chip, radioLabel: radio ? radioChipLabel(radio) : '', range: galRange, rangeOk: galRangeOk,
                              qfOk: galQfOk, qf: galQf, complete: galComplete, noLoss: galNoLoss, view: galView(), dxOk: galDxOk, findOk: galFindOk });
}
function galAdminMsg(t: string) { $('galAdminMsg').textContent = t; }
function galAdminPaint() {
  const bar = $('galAdmin'), row = $('galAdminRow');
  const on = H.admin() && !$('galList').hidden;
  bar.hidden = !on;
  $('galList').classList.toggle('galSelecting', on && galSelecting);
  if (!on) return;
  row.innerHTML = '';
  const lab = document.createElement('span'); lab.className = 'lab'; lab.textContent = 'ADMIN'; row.appendChild(lab);
  const key = (label: string, title: string, go: () => void, danger = false, disabled = false, pressed?: boolean) => {
    const b = document.createElement('button'); b.type = 'button'; b.className = 'btn' + (danger ? ' galDanger' : '') + (pressed ? ' on' : '');
    b.textContent = label; b.title = title; b.disabled = disabled || galBusy;
    if (pressed !== undefined) b.setAttribute('aria-pressed', pressed ? 'true' : 'false');
    b.onclick = go; row.appendChild(b); return b;
  };
  key(galSelecting ? 'DONE' : 'SELECT', galSelecting ? 'Stop selecting — a press opens an item again' : 'Tick items to delete them together',
      () => { galSelecting = !galSelecting; if (!galSelecting) galSel.clear(); galAdminPaint(); galTicksPaint(); }, false, false, galSelecting);
  if (galSelecting) {
    key('SELECT PAGE', 'Tick every item on this page', () => {
      for (const el of Array.from($('galList').querySelectorAll('.sres[data-f]')) as HTMLElement[]) galSel.add(el.dataset.f!);
      galAdminPaint(); galTicksPaint();
    });
    key('CLEAR', 'Untick everything', () => { galSel.clear(); galAdminPaint(); galTicksPaint(); }, false, galSel.size === 0);
    key(`DELETE SELECTED (${galSel.size.toLocaleString('en-GB')})`, 'Delete the ticked items from this server',
        () => void galDeleteSelected(), true, galSel.size === 0);
  }
  key('DELETE ALL SHOWN', 'Delete every item the filters above show — on every page, not just this one',
      () => void galDeleteAllShown(), true, galShownTotal === 0);
}
/** The ticks on the rows (SELECT only) — painted over the list as drawn, never a reload. */
function galTicksPaint() {
  const on = galSelecting && H.admin();
  for (const el of Array.from($('galList').querySelectorAll('.sres[data-f]')) as HTMLElement[]) {
    const f = el.dataset.f!;
    let tick = el.querySelector('.galTick') as HTMLInputElement | null;
    if (!on) { tick?.remove(); el.classList.remove('galSel'); el.removeAttribute('aria-pressed'); continue; }
    if (!tick) {
      tick = document.createElement('input'); tick.type = 'checkbox'; tick.className = 'galTick'; tick.tabIndex = -1;
      tick.setAttribute('aria-hidden', 'true');
      tick.onclick = (e) => { e.stopPropagation(); galToggle(f); };
      el.insertBefore(tick, el.firstChild);
    }
    const sel = galSel.has(f);
    tick.checked = sel; el.classList.toggle('galSel', sel); el.setAttribute('aria-pressed', sel ? 'true' : 'false');
  }
}
function galToggle(f: string) {
  if (galSel.has(f)) galSel.delete(f); else galSel.add(f);
  galAdminPaint(); galTicksPaint();
}
const galKb = (b: number) => formatSize(b);
/** One request to the server's delete. → its answer, or an error said in words. */
async function galPost(query: string, body?: string): Promise<{ ok: boolean; j: any; err: string }> {
  const auth = await H.adminAuth();
  if (!auth) return { ok: false, j: null, err: GALLERY_SIGNIN_ENDED };
  const u = P(`/vibeserver/gallery/delete?${query ? `${query}&` : ''}${auth}`);
  try {
    const r = await fetch(u, { method: 'POST', cache: 'no-store', body: body ?? '', headers: { 'Content-Type': 'text/plain' } });
    const j = await r.json().catch(() => null);
    if (r.ok && j?.ok) return { ok: true, j, err: '' };
    return { ok: false, j, err: galleryDeleteError(r.status, j) };   // ★★ b101 galleryAdmin.ts — the app's words too
  } catch { return { ok: false, j: null, err: galleryDeleteError(0, null) }; }
}
/** After a delete: the list again where it was (renderGallery steps back a page if this one emptied). */
async function galAfterDelete(words: string) {
  await renderGallery(galPage);
  galAdminMsg(words);
}
async function galDeleteOne(it: GalleryItem) {
  if (galBusy || !H.admin()) return;
  const what = isMeshLog(it) ? meshLogTitle(it, Date.now() / 1000) : (galleryTitleText(it.title, it.dx) || it.k.toUpperCase());
  if (!window.confirm(`Delete this item from the server?\n\n${what} · ${galWhen(it.t)} · ${galKb(it.bytes)}\n\nIt cannot be undone. Nobody listening is affected.`)) return;
  galBusy = true;
  const del = $('galDel') as HTMLButtonElement; del.disabled = true; del.textContent = 'DELETING…';
  const r = await galPost('', `${it.f}\n`);
  galBusy = false; del.textContent = 'DELETE'; del.disabled = false;
  if (!r.ok) { window.alert(r.err); return; }
  galSel.delete(it.f);
  galOpenedRow = -1;
  galMeshHide(); passRecordHide(); galTrReset(); galOutlineHide();
  await galAfterDelete(r.j.removed ? `Deleted: ${what}.` : 'That item had already gone.');
}
async function galDeleteSelected() {
  if (galBusy || !H.admin() || !galSel.size) return;
  const names = Array.from(galSel);
  const n = names.length;
  if (!window.confirm(`Delete ${n.toLocaleString('en-GB')} selected item${n === 1 ? '' : 's'} from the server?\n\nIt cannot be undone. Nobody listening is affected.`)) return;
  galBusy = true; galAdminPaint();
  // ★ the server takes up to 1,000 names a request (galleryAdmin.ts galleryDeleteNames — shared with the app)
  const { removed, bytes, err } = await galleryDeleteNames(names, galPost,
    (done, of) => galAdminMsg(`Deleting… ${done.toLocaleString('en-GB')} of ${of.toLocaleString('en-GB')}`));
  galBusy = false;
  if (!err) { galSel.clear(); galSelecting = false; }
  await galAfterDelete(galleryDeletedWords(removed, galKb(bytes), err));
}
async function galDeleteAllShown() {
  if (galBusy || !H.admin()) return;
  const fq = galFilterQuery();
  galBusy = true; galAdminPaint(); galAdminMsg('Counting…');
  const c = await galPost(`all=1&${fq}&dry=1`);
  galBusy = false;
  if (!c.ok) { galAdminPaint(); galAdminMsg(c.err); return; }
  const n = Number(c.j.matched) || 0, until = Number(c.j.until) || 0;
  if (!n || !until) { galAdminPaint(); galAdminMsg('Nothing to delete — the filters show no items.'); return; }
  const ok = window.confirm(galleryDeleteAllConfirm(n, galFilterWords(), galKb(Number(c.j.bytes) || 0)));
  if (!ok) { galAdminPaint(); galAdminMsg(''); return; }
  galBusy = true; galAdminPaint();
  // ★ ≤ 2,000 a request; "more" = what is left of the same count (galleryAdmin.ts galleryDeleteAll — shared with the app)
  const { removed, bytes, err } = await galleryDeleteAll(fq, until, galPost,
    (done) => galAdminMsg(`Deleting… ${done.toLocaleString('en-GB')} of ${n.toLocaleString('en-GB')}`));
  galBusy = false; galSel.clear();
  await galAfterDelete(galleryDeletedWords(removed, galKb(bytes), err));
}
