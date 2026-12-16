/**
 * GalleryOverlay — a VibeServer's GALLERY in the app (V12, 2026-10-22): what the server's decoders heard, kept on the
 * server (vibe_gallery.h) — background decoding while nobody listened (Stuart, for NickB's NAVTEX the night Storm
 * Austen came in) and listeners' own decoders. The same list as the web client's GALLERY key: newest first, filters by
 * decoder, a NAVTEX message / RTTY run / FT8 summary opens as text, a WEFAX chart or SSTV picture as an image, and
 * OPEN hands the item to the phone (its own browser saves or shares it).
 * ★ Text from the air is shown as text, never parsed or linked. Read-only for a listener: nothing here changes the server.
 * ★★★ b101 THE OWNER'S CLEAN-UP (Mac Ha 12-03; Stuart: "ADMIN unlocks it, and a small ADMIN key inside the gallery beside
 *   CLOSE") — the web's gallery ADMIN key: drawn only where the server has an admin password. Already signed in (the
 *   chooser's admin password, or an admin session on the receiver — `adminTicket`): one press, MANAGING. Otherwise it asks
 *   for the password here and takes a ticket (/vibeserver/admin-ticket) of its own, dropped again when MANAGING is left or
 *   the gallery closes. Managing: DELETE on an open item; SELECT → tick rows → DELETE SELECTED; DELETE ALL SHOWN (every item
 *   the filters show, on every page — counted by the server first, confirmed with the count, the filters in words and the
 *   size). POST /vibeserver/gallery/delete (utils/galleryAdmin.ts); no radio, no listener slot, nobody listening affected.
 * ★★ V12 beta 4 — PAGES (utils/galleryPager.ts, the web client's rule): 25 a page, newest first, the pager at the
 *   bottom ("‹ Newer · 1 … 6 7 8 … 14 · Older ›", "Page 7 of 14"); the filter kept across pages, page 1 on a filter
 *   change; BACK from an item returns to the same page and scroll — the list stays MOUNTED (hidden) under the item, so
 *   it is neither reloaded nor scrolled back to the top. An older server sends no "total": its newest 300, no pager.
 * ★ Offered only on a VibeServer (SDRScreen passes `galleryAvail` from client.isVibe): a GALLERY key on a receiver that
 *   has none would be a dead control (AGENTS.md).
 * ★★ TRANSLATE (2026-10-23) beside ‹ BACK on a text item: the message through the phone's own translator — the one
 *   TRANSCRIBE's captions use (Apple Translation / ML Kit), into TRANSLATE TO (the phone's language when that is off).
 *   Line by line, so the layout survives; ZCZC/NNNN, figures, positions, fade markers and garbage are left as received
 *   (utils/galleryTranslate.ts). Shown in place, marked MACHINE TRANSLATION, ORIGINAL toggles back. Drawn only when the
 *   phone can translate, the language is known and is not already the target.
 */
import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { ActivityIndicator, AppState, FlatList, Image, Linking, Modal, Platform, ScrollView, Share, StyleSheet, Text, TouchableOpacity, View } from 'react-native';
import { File, Paths } from 'expo-file-system';
import { galleryPicName, galleryStripName, galleryFileSafe, GALLERY_SKY_NAME } from '../utils/gallerySaveName';   // ★★ 12-14 the web's download names
import { SafeAreaView } from 'react-native-safe-area-context';
import { usePopupTheme, scrollLane, type PopupTokens } from './PopupShell';
import { ModeLabel } from './ModeIcon';
import { withReadAuth, resolveVibeAdminAuth } from '../services/vibeAuth';
import TextInput from './TvTextInput';
import { appAlert } from './AppAlert';
// ★★★ b101 THE OWNER'S CLEAN-UP (the web's gallery ADMIN key, 3bac3d813 / 8e7ad2cda) — the rules in one place
import { galleryTicketQuery, galleryFilterQuery, galleryFilterWords, galleryDeleteError, galleryTicketError, galleryDeletedWords,
         galleryDeleteNames, galleryDeleteAll, galleryDeleteAllConfirm, GALLERY_SIGNIN_ENDED } from '../utils/galleryAdmin';
import TlmCharts from './TlmCharts';   // ★★ beta91 TELEMETRY CHARTS: a FUNcube pass item is shown as its charts
import { tlmLoadPasses, tlmParseCsv, tlmSatOfTitle, type TlmPass } from '../utils/tlmCharts';
// ★★ 12-14 AMATEUR SPOTS + PSK REPORTER, the web gallery's tabs (beta90's one-line RANK card is replaced by the latter)
import GalleryAmateurTab, { AM_FIND_PLACEHOLDER, AM_NOTE } from './GalleryAmateurTab';
import GalleryPskrTab from './GalleryPskrTab';
import { rowTitle as amRowTitle, type HistRow } from '../utils/amateurSpots';
import { galleryClampPage, galleryPageCount, galleryPageLabel, galleryPageQuery, galleryPagerSlots,
         GALLERY_RANGES, GALLERY_RANGE_KEY, galleryRangeOf, galleryRangeQuery, galleryRangePhrase, galleryKnowsRange, galleryRangeFooter,
         galleryKindsOf, galleryKindShown, galleryKindKeep, galleryKindCount, galleryCount, galleryLessSums, type GalleryKinds }
  from '../utils/galleryPager';
import AsyncStorage from '@react-native-async-storage/async-storage';
// ★★ b101 the DX key and the search — the web gallery's rules (src/utils/galleryDx.ts)
import { GALLERY_DX_KEY, GALLERY_DX_STEPS, GALLERY_FAR_LABEL, GALLERY_FIND_PLACEHOLDER, galleryDxOf, galleryDxShown, galleryKnowsFind, galleryKnowsSnrSort, GALLERY_NEWEST_LABEL, GALLERY_STRONGEST_LABEL, GALLERY_STRONGEST_HINT,
         galleryViewQuery, galleryDistChip, galleryTitleText, galleryDxLabel, galleryDxStepLabel, galleryViewEmpty, galleryViewFooter, galleryFindClean,
         type GalleryDxView } from '../utils/galleryDx';
// ★★ b101 ROTATE in the item viewer — the web gallery's rules (src/utils/galleryRotate.ts)
import { GALLERY_ROT_KEY, galleryRotNext, galleryRotsOf, galleryRotOf, galleryRotSet, galleryRotOk, galleryRotUrl, galleryRotLabel,
         type GalleryRots } from '../utils/galleryRotate';
// ★★ b101 SHIFT + SLANT for a WEFAX chart — the web gallery's rules (src/utils/galleryAlign.ts)
import { GALLERY_ALIGN_KEY, GALLERY_ALIGN_NONE, GALLERY_ALIGN_SETTLE_MS, GALLERY_SHIFT_STEPS, GALLERY_SLANT_STEPS, galleryAlignsOf,
         galleryAlignOf, galleryAlignSet, galleryAlignNudge, galleryAlignOk, galleryAlignUrl, galleryAlignLabel, galleryAlignIsNone,
         type GalleryAligns, type GalleryAlign } from '../utils/galleryAlign';
import { galleryOriginTag, galleryOriginWords } from '../utils/galleryOrigin';
import { logRadioChoices, keepRadioPick, radioQuery, heardByText, radioChipLabel, type LogRadio } from '../utils/logRadio';   // ★ beta92
import { langName } from '../services/transcriber';
// ★ the translate key's plan and run, shared with the NAVTEX map's cards (MapOverlay) — one implementation
import { planGalleryTranslate, runGalleryTranslate, galleryTranslateBanner, type GalleryTrPlan } from '../services/galleryTranslatePlan';
import { ismIsNodeCard, ismNodesParse, ismGalMerge, ismNodeCardBand, type IsmGalNode } from '../services/ism';
import { navSanitise, navGalSummary, NAV_GAL_WORDS, type NavReport } from '../services/navtexMap';
import { dscGalSummary, dscPinsFromGallery, DSC_GAL_WORDS } from '../services/shippingMap';   // ★ beta88 the DSC row
import { digiGalCard, digiGalQuery, digiGalItemWindow, DIGI_GAL_KINDS } from '../utils/digiMapShared';
// ★ V12 METEOR LRPT's MAP OUTLINE (src/utils/lrptOutline.ts — the web page's rule; the switch is lrptOutlineLive.ts's)
import Svg, { Path as SvgPath, Text as SvgText } from 'react-native-svg';
import PassRecordView from './PassRecordView';   // ★★ beta98 the pass record
import { parsePassRecord, passRecordOfItem, type PassRecord } from '../services/constellation';
import { parseOutline, outlineOfItem, isOutlineItem, outlineKeyLabel, outlineKeyA11y, outlineWhyLine, outlineDownloadUrl,
         outlineLabelSize, OUTLINE_INK, type Outline } from '../utils/lrptOutline';
import { useLrptOutline } from '../services/lrptOutlineLive';
import SkyPlotView from './SkyPlotView';
import MeshLogView from './MeshLogView';   // ★★ b98 the hourly mesh log, as a list
import ModeIcon from './ModeIcon';
import { isMeshLog, meshIsLive, meshLogTitle, meshNetIconId, meshNetOf } from '../utils/meshLog';
import { modeIconFor } from '../utils/modeIcons';
import { NavtexQualityRow, SnrStripText, SnrTimeline } from './NavtexQuality';
import { SnrLogText } from './SnrChip';   // ★ beta96 the day logs' kept SNRs
import { SNR_LOG_MODE } from '../utils/snrColour';   // ★★ beta96 NAVTEX decode quality + SNR
import { fileBodyStart, fileTextBase, navtexSnrLine, snrOfItem, snrRanges, splitOfItem, type NavtexQualityFields } from '../utils/navtexQuality';   // ★★ 2026-11-24 THE SKY PLOT (src/utils/skyPlot.ts)
import { parseSkyPlotJson, skyPlotQuery, skySelKind, skySelValid, skySourcesLine, skySummaryFor, SKY_PLOT_WHAT, SKY_SEL_ALL, type SkyMode, type SkyScope, type SkyPlotData, type SkySel } from '../utils/skyPlot';
// ★★ beta98 WAS IT THE SIGNAL OR US? every item's SNR chip + ⚠, a picture's strip, the open item's verdict (captureQuality.ts)
import { CAPTURE_HELP, QUALITY_FILTERS, captureOf, qualityQuery, type QualityFilter } from '../utils/captureQuality';
// ★★ b101 LIVE NOW — items being received right now, and watching one (src/utils/galleryLive.ts, the web gallery's rules)
import GalleryLiveView from './GalleryLiveView';
import { galleryKnowsLive, liveHeading, liveListDelay, liveRowLine, liveWatchingLine, parseLiveList, type LiveList, type LiveRow } from '../utils/galleryLive';
import { CaptureActivity, CaptureChipInline, CaptureStrip, CaptureVerdict, captureHasActivity } from './CaptureQuality';

export interface GalleryItem extends NavtexQualityFields {   // ★ beta96 NAVTEX decode quality + SNR timeline (navtexQuality.ts)
  f: string; k: string; o: string; t: number; hz: number; m: string; d: string; p: string; r: string;
  title: string; partial?: boolean; wl?: boolean; bytes: number;
  /** ★ V12 2026-10-25: a standing card's slot ("ismsum-433-…"), and an item's own download name ("ISM 433.92 2026-10-25.txt"). */
  s?: string; dn?: string;
  /** ★ V12 2026-10-26 (DSC): 3 distress · 2 urgency · 1 safety, and the position a call sent ("plat"/"plon"). */
  lv?: number; plat?: number; plon?: number;
  /** ★ V12 beta92 the radio id(s) that heard it ("a1b2c3d4[,…]"; absent = unknown — vibe_log_radio.h). */
  ri?: string;
  /** ★ V12 METEOR LRPT: the pass's map outline item ("geo"), or why it has none ("gw") — lrptOutline.ts outlineOfItem. */
  geo?: string; gw?: string;
  /** ★★ b98 an hourly mesh log (kind "meshlog", vibe_mesh_gallery.h): its network, messages kept, past the cap. */
  mnet?: string; mn?: number; mx?: number;
  /** ★★ beta98 the SNR + capture health record (src/utils/captureQuality.ts captureOf); absent = none. */
  cq?: unknown;
  /** ★★ b101 the transmitter's distance, km (vibe_gallery_dx.h; absent = not measured / an older server). */
  dx?: number;
}
const PSKR_KIND = 'pskr', AM_KIND = 'ft8';
const KINDS: { id: string; label: string }[] = [
  { id: '', label: 'ALL' }, { id: 'navtex', label: 'NAVTEX' }, { id: 'rtty', label: 'RTTY' },
  { id: 'wefax', label: 'WEFAX' }, { id: 'sstv', label: 'SSTV' },
  // ★ 'DIGITAL SPOTS' (Stuart 2026-10-28): the ft8 kind holds FT8 cards AND the Band digital-spots summaries (every mode)
  // ★★ 12-14 AMATEUR SPOTS (the web's 12-10 name — it holds CW, PSK and RTTY spots too): on a server that sends the summaries
  //    as a history ("sum":true) the key opens the live readout + hourly band tables (GalleryAmateurTab), counting the cards
  { id: 'ft8', label: 'AMATEUR SPOTS' },
  // ★★ V12 2026-10-25: CW — a listener's decoded text (a run) and the skimmer's spots summary cards (vibe_bgdecode.h)
  { id: 'cw', label: 'CW' },
  // ★★ V12 2026-10-26: PSK31/63 — the same, from the server's PSK decoder and skimmer
  { id: 'psk', label: 'PSK' },
  // ★★ 12-14 PSK REPORTER — this server's places, trends and every band (GalleryPskrTab); drawn only while the server
  //    reports to PSK Reporter (ranks.json "on"), no count. Replaces beta90's RANK card.
  { id: PSKR_KIND, label: 'PSK REPORTER' },
  // ★★ V12 2026-10-25: ISM — each band's day as a .txt of readings, and the day's summary card (vibe_ism_gallery.h)
  { id: 'ism', label: 'ISM' },
  // ★★ b98 MESH: the mesh networks' public messages, one list per network per UTC hour (vibe_mesh_gallery.h, MeshLogView)
  { id: 'meshlog', label: 'MESH' },
  // ★★ V12 2026-10-26: NDB — each day's heard log (a card) and its map (a picture) (vibe_ndb_gallery.h)
  { id: 'ndb', label: 'NDB' },
  // ★★ V12: AIS (ships) and APRS (stations) — each a day's log of messages and a summary card of who was heard (the web's chips)
  { id: 'ais', label: 'AIS' }, { id: 'aprs', label: 'APRS' },
  // ★★ V12 2026-10-26: DSC — each frequency's day of calls as a .txt, every distress/urgency call on its own (vibe_dsc_gallery.h)
  { id: 'dsc', label: 'DSC' },
  { id: 'sitora', label: 'SITOR-A' },
  // ★★ V12 balloons: the reports as a run, and each SSDV picture (a .jpg) — vibe_bgdecode.h BalloonGalleryTap
  { id: 'balloon', label: 'BALLOONS' },
  // ★★ V12 beta91 FUNcube telemetry: a .csv per pass (shown as charts) and the day's log (vibe_fctlm_gallery.h)
  // ★ beta92: METEOR LRPT pictures — the web page had the key, the app never did (Stuart 11-23, "the meteor button is also missing")
  { id: 'lrpt', label: 'METEOR' },
  { id: 'fctlm', label: 'FUNCUBE' },
  // ★★ 2026-11-24 ORBCOMM: each pass's sky plot (a PNG, "ORBCOMM · …") — and the SKY PLOT row on its first page
  { id: 'orbcomm', label: 'ORBCOMM' },
  // ★★★ beta96 maps2 SONDES and the VOR MAP: each day's positions as a card (vibe_posgal.h) — the AIR & SEA map draws them when the mode is off
  { id: 'sondes', label: 'SONDES' }, { id: 'vormap', label: 'VOR' },
];
/** ★★ 2026-11-24 the gallery kinds whose first page carries the SKY PLOT row */
const SKY_KINDS = ['', 'orbcomm', 'lrpt', 'fctlm'];   // ★★★ b100 Meteor and FUNcube feed it too
/** ★★ beta91 a FUNcube pass item (its CSV) — drawn as charts, not as text */
export const isTlmPass = (it: { k: string; f: string }) => it.k === 'fctlm' && /\.csv$/i.test(it.f);
/** ★★ beta91 TELEMETRY CHARTS: a server's gallery as a reader — a path ("/vibeserver/gallery.json?…") → its text, or
 *  null (not there / no gallery). The SATELLITE box's LAST PASSES and a pass item read through it. */
export function galleryReader(base: string, readAuth = '', ticketQ = ''): (path: string) => Promise<string | null> {
  const b = base.replace(/\/+$/, '');
  return async (path: string) => {
    try { const r = await fetch(withReadAuth(`${b}${path}`, readAuth, ticketQ), { cache: 'no-store' } as any); return r.ok ? await r.text() : null; }
    catch { return null; }
  };
}
const p2 = (n: number) => String(n).padStart(2, '0');
export function galleryWhen(t: number): string {
  const d = new Date(t * 1000);
  return `${d.getUTCFullYear()}-${p2(d.getUTCMonth() + 1)}-${p2(d.getUTCDate())} ${p2(d.getUTCHours())}:${p2(d.getUTCMinutes())} UTC`;
}
export function galleryFreq(hz: number): string { return hz < 30e6 ? `${(hz / 1e3).toFixed(1)} kHz` : `${(hz / 1e6).toFixed(4)} MHz`; }
function size(b: number): string { return b >= 1_048_576 ? `${(b / 1_048_576).toFixed(1)} MB` : b >= 1024 ? `${Math.round(b / 1024)} KB` : `${b} B`; }

export default function GalleryOverlay({ visible, base, readAuth = '', translateTo = '', onClose, onNodesMap, onNavtexMap, onShipMap, onDigiMap, radioNow = '',
                                         adminTicket = '', adminHint = false }: {
  /** TRANSCRIBE's TRANSLATE TO ('' = off → the phone's own language). */
  visible: boolean; base: string; readAuth?: string; translateTo?: string; onClose: () => void;
  /** ★★ V12 2026-11-01 (Stuart: "being able to open up the map in the Gallery … we can see which stations we received"):
   *  a day's "stations received" card (slot "ismnodes-…", vibe_ism_gallery.h) has MAP — its nodes, handed to the screen's
   *  ISM map. Absent where there is no map (Apple TV): no key. */
  onNodesMap?: ((title: string, nodes: IsmGalNode[], rx: { lat: number; lon: number } | null, refresh: (() => Promise<IsmGalNode[] | null>) | null) => void) | null;
  /** ★★ V12 2026-11-01: the NAVTEX stations received — a standing row on the first page of ALL / NAVTEX with MAP. */
  onNavtexMap?: (() => void) | null;
  /** ★★ V12 2026-11-02 THE SHIPPING MAP from a row: a DSC call's pinned position (DSC first, on that call) or an AIS day
   *  (the ships first). The keys are shippingMap.ts's (a gallery DSC pin is "d:g:<file>"). */
  onShipMap?: ((focus: 'dsc' | 'ships', key: string) => void) | null;
  /** ★★ beta92 THE DIGI MODES MAP from the gallery (the web's SPOTS row and a spots card's MAP): the window to open on. Absent
   *  where there is no map (Apple TV): no key. */
  onDigiMap?: ((window: string) => void) | null;
  /** ★★ 2026-11-24 the radio this screen is on (its …/r/<id>, '' = a one-radio server) — the SKY PLOT opens on it */
  radioNow?: string;
  /** ★★★ b101 the screen's admin credential ('' = not signed in) — only a TICKET counts here (galleryTicketQuery): a nonce
   *  pair is spent on one request. Also carried on the gallery's reads, so a private gallery answers its owner. */
  adminTicket?: string;
  /** ★★★ b101 the screen already knows this server has an admin password (hwinfo adminSet) — the ADMIN key without asking. */
  adminHint?: boolean;
}) {
  const pt = usePopupTheme();
  const s = useMemo(() => makeStyles(pt), [pt]);
  const b = base.replace(/\/+$/, '');
  /* ★★★ b101 THE OWNER'S CLEAN-UP — who is signed in. The screen's ticket (the chooser's admin password, an admin session)
   *  or one this gallery took itself (selfTicket: asked for here, renewed while held, dropped on leaving / closing). */
  const [selfTicket, setSelfTicket] = useState('');
  const ticketQ = galleryTicketQuery(adminTicket) || selfTicket;
  const [managing, setManaging] = useState(false);
  const adminOn = managing && !!ticketQ;
  const [srvAdmin, setSrvAdmin] = useState(false);   // the server's vibeserver.json "admin": it has a password
  const keyAvail = srvAdmin || adminHint || !!ticketQ;
  const [pwOpen, setPwOpen] = useState(false);
  const [pw, setPw] = useState('');
  const [pwMsg, setPwMsg] = useState('');
  const [pwBusy, setPwBusy] = useState(false);
  const [selecting, setSelecting] = useState(false);
  const [sel, setSel] = useState<ReadonlySet<string>>(() => new Set());
  const [adminMsg, setAdminMsg] = useState('');
  const [busy, setBusy] = useState(false);
  const [shownTotal, setShownTotal] = useState(0);
  const [kind, setKind] = useState('');
  /** ★★ b101 the whole store's per-kind counts (gallery.json "kinds") — only the keys with items are drawn; null = an older
   *  server (every key, as before). */
  const [kinds, setKinds] = useState<GalleryKinds | null>(null);
  /* ★★ 12-14 (the web's 12-10) a server that leaves the spot summary cards out of its lists (?nosum=1, its "sum":true)
   *  shows them as AMATEUR SPOTS' history instead; every list asks nosum=1 (an older server ignores it). */
  const [sumOk, setSumOk] = useState(false);
  /** ★★ 12-14 the PSK REPORTER key: only while the server reports to PSK Reporter (ranks.json "on") */
  const [pskrOn, setPskrOn] = useState(false);
  /* ★★ V12 beta92 THE RADIO FILTER (src/utils/logRadio.ts, docs/v12/LOG-RADIO-FILTER.md): the gallery stays one per
   *  server; the chips ALL RADIOS · each radio by name appear only when the list holds items from 2+ radios. A view. */
  const [radio, setRadio] = useState('');
  const [radios, setRadios] = useState<LogRadio[] | null>(null);
  /* ★★ V12 beta92 THE TIME RANGE (Stuart, 2026-11-23: "the gallery needs some sorting last hour last day last week last
   *  month buttons"): the maps' keys 1 H · 24 H · 7 DAYS · 30 DAYS · ALL, sent as since= (a view). Remembered on this
   *  device (AsyncStorage); default ALL. Drawn only when the server says it knows since= — never dead keys. */
  const [range, setRange] = useState('all');
  const [rangeOk, setRangeOk] = useState(false);
  const [rangeLoaded, setRangeLoaded] = useState(false);
  useEffect(() => {
    AsyncStorage.getItem(GALLERY_RANGE_KEY).then((v) => setRange(galleryRangeOf(v))).catch(() => {}).finally(() => setRangeLoaded(true));
  }, []);
  const pickRange = (id: string) => {
    setRange(id); setPage(1);
    AsyncStorage.setItem(GALLERY_RANGE_KEY, id).catch(() => {});
  };
  /* ★★ beta98 THE QUALITY FILTERS (the web's rule): COMPLETE and the signal keys, on each item's OWN scale — views of the
   *  server's list, drawn only when it answers "qf":true (an older server: no dead keys). For this opening only. */
  const [qf, setQf] = useState<QualityFilter>('');
  const [complete, setComplete] = useState(false);
  const [noLoss, setNoLoss] = useState(false);
  const [qfOk, setQfOk] = useState(false);
  const [qHelp, setQHelp] = useState(false);
  /* ★★ b101 THE DX KEY AND THE SEARCH (Stuart 12-04: "add a DX button, that would be great"): views of the server's list
   *  (gallery.json ?dx= &sort=dx &find=), drawn only when it says it knows them (galleryDx.ts — no dead keys: an older
   *  server, or one that has measured nothing past 1,000 km, draws no DX key). The threshold is remembered on this device;
   *  DX on / off and the search are this opening's. */
  const [dxOn, setDxOn] = useState(false);
  const [dxKm, setDxKm] = useState(galleryDxOf(null));
  const [dxMenu, setDxMenu] = useState(false);
  const [far, setFar] = useState(false);
  const [strong, setStrong] = useState(false);   // ★★ 12-13 NEWEST | STRONGEST
  const [snrOk, setSnrOk] = useState(false);
  const [findText, setFindText] = useState('');
  const [find, setFind] = useState('');
  const [dxOk, setDxOk] = useState(false);
  const [findOk, setFindOk] = useState(false);
  useEffect(() => { AsyncStorage.getItem(GALLERY_DX_KEY).then((v) => setDxKm(galleryDxOf(v))).catch(() => {}); }, []);
  useEffect(() => {   // ★ typing settles before the list is asked again
    const t = setTimeout(() => { const f = galleryFindClean(findText); if (f !== find) { setFind(f); setPage(1); } }, 350);
    return () => clearTimeout(t);
  }, [findText]);   // eslint-disable-line react-hooks/exhaustive-deps
  const view: GalleryDxView = { dx: dxOn, dxKm, far, find, strong };
  /* ★★ b101 ROTATE (Stuart 12-04: the DWD schedule is sent sideways): 90° clockwise a press, remembered per item on this
   *  device. The server turns the picture (?rot=), so what is shown, zoomed and saved is the same picture; offered only on
   *  a PNG from a server that says "rot":true. While turned, the on-screen strip and outline (the upright picture's) go. */
  const [rotServer, setRotServer] = useState(false);
  const [rots, setRots] = useState<GalleryRots>({});
  useEffect(() => { AsyncStorage.getItem(GALLERY_ROT_KEY).then((v) => setRots(galleryRotsOf(v))).catch(() => {}); }, []);
  /* ★★ b101 SHIFT + SLANT (Stuart 12-04: a weak WEFAX chart saved split round its margin bar, or leaning): nudges,
   *  remembered per item on this device. The server moves the chart (?shift=&slant=) before a strip or a turn, so what is
   *  shown, zoomed and saved is one picture. The picture is asked for again GALLERY_ALIGN_SETTLE_MS after the last press. */
  const [alServer, setAlServer] = useState(false);
  const [aligns, setAligns] = useState<GalleryAligns>({});
  useEffect(() => { AsyncStorage.getItem(GALLERY_ALIGN_KEY).then((v) => setAligns(galleryAlignsOf(v))).catch(() => {}); }, []);
  const nudgeOpen = (f: string, what: 's' | 'k', step: number) => {
    setAligns((m) => {
      const n = galleryAlignSet(m, f, galleryAlignNudge(galleryAlignOf(m, f), what, step));
      AsyncStorage.setItem(GALLERY_ALIGN_KEY, JSON.stringify(n)).catch(() => {});
      return n;
    });
  };
  const resetOpen = (f: string) => {
    setAligns((m) => {
      const n = galleryAlignSet(m, f, GALLERY_ALIGN_NONE);
      AsyncStorage.setItem(GALLERY_ALIGN_KEY, JSON.stringify(n)).catch(() => {});
      return n;
    });
  };
  const turnOpen = (f: string, now: number) => {
    setRots((m) => {
      const n = galleryRotSet(m, f, galleryRotNext(now));
      AsyncStorage.setItem(GALLERY_ROT_KEY, JSON.stringify(n)).catch(() => {});
      return n;
    });
  };
  const pickDxKm = (km: number) => {
    setDxKm(km); setDxMenu(false);
    AsyncStorage.setItem(GALLERY_DX_KEY, String(km)).catch(() => {});
    if (dxOn) setPage(1);
  };
  const [page, setPage] = useState(1);
  const [pages, setPages] = useState(1);
  const [items, setItems] = useState<GalleryItem[] | null>(null);
  const listRef = React.useRef<FlatList<GalleryItem>>(null);
  const [note, setNote] = useState('');
  /* ★★ 12-14 THE LIST FAILED TO LOAD: only the note shows (the web's renderGallery empties the list and says why) —
   *  never "Nothing decoded yet…" above "This server has no gallery", two lines that contradict each other. */
  const [loadErr, setLoadErr] = useState(false);
  const [rangeShown, setRangeShown] = useState('all');   // ★ beta92 the range the shown list was answered for
  const [open, setOpen] = useState<GalleryItem | null>(null);
  // ★★ b101 LIVE NOW: does this server stream them (gallery.json "live":true — an older one: nothing drawn), the list, the one watched
  const [liveOk, setLiveOk] = useState(false);
  const [liveList, setLiveList] = useState<LiveList | null>(null);
  const [liveRow, setLiveRow] = useState<LiveRow | null>(null);
  const [text, setText] = useState('');
  const [textOk, setTextOk] = useState(false);
  // ★★ beta91 the open pass item's charts: its own pass, and the passes up to it
  const [tlmAcross, setTlmAcross] = useState<TlmPass[] | null>(null);
  const tlmPass = useMemo(() => (open && isTlmPass(open) && textOk ? tlmParseCsv(text) : null), [open, text, textOk]);
  useEffect(() => {
    setTlmAcross(null);
    if (!open || !isTlmPass(open)) return;
    let live = true;
    void tlmLoadPasses(galleryReader(b, readAuth, ticketQ), tlmSatOfTitle(open.title), open.t).then((x) => { if (live) setTlmAcross(x); });
    return () => { live = false; };
  }, [open, b, readAuth]);
  // ★ TRANSLATE: the plan (what is sent, from what, into what), the result, which is shown, and what to say.
  const [trPlan, setTrPlan] = useState<GalleryTrPlan | null>(null);
  const [trText, setTrText] = useState<string | null>(null);
  const [showTr, setShowTr] = useState(false);
  const [trBusy, setTrBusy] = useState(false);
  const [trNote, setTrNote] = useState('');

  // ★ read in load's catch without making load depend on it (a dependency would refetch on every page-count change)
  const pagesRef = useRef(1); pagesRef.current = pages;
  const load = useCallback(async () => {
    if (kind === PSKR_KIND) { setItems([]); setNote(''); setLoadErr(false); return; }   // ★★ 12-14 the tab is not a list (GalleryPskrTab)
    setItems(null); setNote(''); setLoadErr(false);
    try {
      // ★★ b101 the view's params go only once its keys were drawn (dxOn / find can only be set from them)
      let r = await fetch(withReadAuth(`${b}/vibeserver/gallery.json?${galleryPageQuery(page, kind)}${radioQuery(radio)}${galleryRangeQuery(range)}${qualityQuery(qf, complete, noLoss)}`
        + galleryViewQuery({ dx: dxOn, dxKm, far, find, strong }, true, true, strong) + '&nosum=1', readAuth, ticketQ), { cache: 'no-store' } as any);
      let j = await r.json();
      const sOk = r.ok && j?.sum === true;   // ★★ 12-14 AMATEUR SPOTS' history instead of the summary cards
      setSumOk(sOk);
      setLiveOk(r.ok && galleryKnowsLive(j));   // ★★ b101 LIVE NOW
      setRangeOk(r.ok && galleryKnowsRange(j || {}));
      setQfOk(r.ok && j?.qf === true);   // ★★ beta98 (an older server ignores the params: the keys are not drawn)
      if (r.ok) setRotServer(j?.rot === true);   // ★★ b101 this server turns pictures (?rot=)
      if (r.ok) setAlServer(j?.al === true);     // ★★ b101 …and shifts / straightens a WEFAX chart (?shift=&slant=)
      {   // ★★ b101 the DX key and the search — only what this server knows; a DX key no longer offered is let go
        const dOk = r.ok && galleryDxShown(j), fOk = r.ok && galleryKnowsFind(j);
        setDxOk(dOk); setFindOk(fOk);
        if (r.ok) { const sOk = galleryKnowsSnrSort(j); setSnrOk(sOk); if (!sOk && strong) { setStrong(false); setPage(1); return; } }   // ★★ 12-13
        if (r.ok && ((!dOk && dxOn) || (!fOk && find))) { if (!dOk) { setDxOn(false); setFar(false); } if (!fOk) { setFind(''); setFindText(''); } setPage(1); return; }
      }
      {   // ★ beta92 the radio chips: a pick no longer offered (one radio left in this kind) falls back to ALL
        const choices = logRadioChoices(j?.radios);
        setRadios(choices);
        const kept = keepRadioPick(radio, choices);
        if (kept !== radio) { setRadio(kept); setPage(1); return; }
      }
      if (r.ok && !j?.error) {   // ★★ b101 only the kinds this server has; a pick a clean-up emptied falls back to ALL
        const ks = galleryKindsOf(j?.kinds);
        setKinds(ks);
        const kk = galleryKindKeep(kind, ks, sOk);
        if (kk !== kind) { setKind(kk); setPage(1); return; }
      }
      const paged = typeof j?.total === 'number';
      if (r.ok && !j?.error && !paged) {   // ★ an older server: its newest 300, no pages
        r = await fetch(withReadAuth(`${b}/vibeserver/gallery.json?limit=300${kind ? `&kind=${kind}` : ''}`, readAuth, ticketQ), { cache: 'no-store' } as any);
        j = await r.json();
      }
      // ★ V12 2026-11-04 a failed PAGE keeps the pager (Stuart: "trying to go back pages … the page buttons disappeared") —
      //   only a server with no gallery at all (404) loses it. Same rule as the web client.
      if (!r.ok || j?.error) { setItems([]); setLoadErr(true); setShownTotal(0); if (r.status === 404) setPages(1); setNote(String(j?.error || 'This server has no gallery.')); return; }
      const n = paged ? galleryPageCount(j.total) : 1;
      setPages(n);
      // ★★★ b101 what DELETE ALL SHOWN would take — nothing to offer on an empty list
      setShownTotal(paged ? Number(j.total) || 0 : Array.isArray(j.items) ? j.items.length : 0);
      if (paged && page > n && j.total > 0) { setPage(n); return; }   // ★ the gallery shrank under us
      // ★ V12 a METEOR pass's map outline is data for its pictures, never a row of its own (lrptOutline.ts)
      const shownItems = Array.isArray(j.items) ? (j.items as GalleryItem[]).filter((it) => !isOutlineItem(it)) : [];
      setItems(shownItems);
      listRef.current?.scrollToOffset({ offset: 0, animated: false });
      // ★★ The footer counts what is SHOWN (galleryPager.ts galleryFooter): the filter's kind, then the whole gallery.
      //    ★ 12-14 the whole view (STRONGEST too) and the rows shown — the web's call, argument for argument
      setNote(j.enabled === false ? 'This server keeps no gallery.'
        : galleryViewFooter(j.total, { dx: dxOn, dxKm, far, find, strong }, galleryDxShown(j), galleryKnowsFind(j),
                            galleryRangeFooter(sOk ? galleryLessSums(j) : j, kind, KINDS.find((k) => k.id === kind)?.label || kind.toUpperCase(), range, size, shownItems.length)));
      setRangeShown(j.since ? range : 'all');
    } catch { setItems([]); setLoadErr(true); setNote(pagesRef.current > 1 ? 'That page did not load — try again, or pick another page.' : 'This server has no gallery (it may need updating).'); }
  }, [b, kind, page, readAuth, radio, range, qf, complete, noLoss, ticketQ, dxOn, dxKm, far, find, strong]);
  // ★ Loaded on opening, a filter and a page — NOT on BACK from an item (the list under it is still there).
  useEffect(() => { if (visible && rangeLoaded) void load(); }, [visible, load, rangeLoaded]);
  const loadRef = useRef(load); loadRef.current = load;
  const liveBeforeRef = useRef<LiveList | null>(null);   // ★ LIVE NOW's last list, kept across an opened item
  /* ★★ b101 LIVE NOW's list: read with page 1, then at most every 45 s while the list shows and the app is in front (backing
   *  off on failures) — never a tight poll (the 11-24 Workers incident). */
  useEffect(() => {
    // ★★ 12-14 not under AMATEUR SPOTS' history or PSK REPORTER (no list to put it on — the web's liveListStop)
    if (!visible || !liveOk || page !== 1 || open || liveRow || kind === PSKR_KIND || (kind === AM_KIND && sumOk)) { if (!liveOk || !visible) setLiveList(null); return; }
    let alive = true, fails = 0;
    let t: ReturnType<typeof setTimeout> | null = null;
    const read = async () => {
      if (!alive) return;
      if (AppState.currentState === 'active') {
        try {
          const r = await fetch(withReadAuth(`${b}/vibeserver/gallery/live.json`, readAuth, ticketQ), { cache: 'no-store' } as any);
          const l = r.ok ? parseLiveList(await r.json()) : null;
          if (alive) setLiveList(l);
          // ★★ (Stuart 12-04) one that was live and is not now has finished: reload page 1 so a saved one shows in the list
          // ★★ the list from BEFORE an item was opened is kept (liveBeforeRef): rows that finished while it was open reload
          //    page 1 on the first read after BACK, not only after leaving the gallery
          const before = liveBeforeRef.current;
          if (alive && before && l && before.items.some((x) => !l.items.some((y) => y.id === x.id))) void loadRef.current();
          if (l) liveBeforeRef.current = l;
          fails = r.ok ? 0 : fails + 1;
        } catch { fails++; }
      }
      if (alive) t = setTimeout(() => { void read(); }, liveListDelay(fails));
    };
    void read();
    return () => { alive = false; if (t) clearTimeout(t); };
  }, [visible, liveOk, page, !!open, !!liveRow, b, readAuth, ticketQ, kind, sumOk]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { if (!visible) { setLiveRow(null); setLiveList(null); } }, [visible]);
  useEffect(() => { if (!visible) { setOpen(null); setPage(1); setRadio(''); setKinds(null); setQf(''); setComplete(false); setNoLoss(false); setQHelp(false);
                                setDxOn(false); setFar(false); setDxMenu(false); setFind(''); setFindText(''); setStrong(false); } }, [visible]);

  // ★ the NAVTEX stations row: asked once per opening, on page 1 of ALL / NAVTEX
  const [navSum, setNavSum] = useState<NavReport | null>(null);
  const navWords = useMemo(() => navGalSummary(navSum), [navSum]);
  useEffect(() => {
    if (!visible || !onNavtexMap || page !== 1 || (kind !== '' && kind !== 'navtex')) { setNavSum(null); return; }
    let live = true;
    fetch(withReadAuth(`${b}/vibeserver/gallery/navtex-stations.json?since=0`, readAuth, ticketQ), { cache: 'no-store' } as any)
      .then((r) => (r.ok ? r.json() : null)).then((j) => { if (live) setNavSum(navSanitise(j)); }).catch(() => {});
    return () => { live = false; };
  }, [visible, kind, page, b, readAuth, !!onNavtexMap]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ beta88 THE DSC CALLS WITH A POSITION (Stuart, 2026-11-20: "i have no map button to view them from the gallery on the
   *  pi500") — the web's standing row: on page 1 of ALL / DSC, MAP opens the SHIPPING MAP, DSC first. Only when the gallery
   *  holds a pinned DSC call (dscGalSummary; no dead control). */
  const [dscSum, setDscSum] = useState<string | null>(null);
  /* ★★ beta92 THE DIGI MODES MAP ROW (Stuart 11-23: the web's ALL page has "SPOTS · DIGI MODES MAP · 5,000 stations heard ·
   *  FT8 4175 · …" with MAP, the app had none): page 1 of ALL and the spot kinds, the radio filter's pick, the web's words
   *  (digiMapShared.ts digiGalCard). No row where the store has nothing (never a dead MAP key). */
  const [digiC, setDigiC] = useState<{ title: string; src: string } | null>(null);
  useEffect(() => {
    if (!visible || !onDigiMap || page !== 1 || !(kind === '' || DIGI_GAL_KINDS.includes(kind))) { setDigiC(null); return; }
    let live = true;
    fetch(withReadAuth(`${b}${digiGalQuery(Date.now() / 1000)}${radioQuery(radio)}`, readAuth, ticketQ), { cache: 'no-store' } as any)
      .then((r) => (r.ok ? r.json() : null)).then((j) => { if (live) setDigiC(digiGalCard(j)); }).catch(() => {});
    return () => { live = false; };
  }, [visible, kind, page, b, readAuth, radio, !!onDigiMap]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ 12-14 THE PSK REPORTER KEY (the web's pskrKeyCheck): asked with each list the gallery shows — the key only while the
   *  server reports to PSK Reporter; a tab open on a server that stopped falls back to ALL. */
  useEffect(() => {
    if (!visible) return;
    let live = true;
    fetch(withReadAuth(`${b}/vibeserver/gallery/ranks.json`, readAuth, ticketQ), { cache: 'no-store' } as any)
      .then((r) => (r.ok ? r.json() : null)).catch(() => null).then((j) => {
        if (!live) return;
        const on = !!j && j.on === true;
        setPskrOn(on);
        if (!on && kind === PSKR_KIND) { setKind(''); setPage(1); }
      });
    return () => { live = false; };
  }, [visible, kind, page, b, readAuth]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ 12-14 the two tabs' reads (the overlay's auth) and a history row's card opened as an item (the web's open()) */
  const getJson = useCallback((path: string) => fetch(withReadAuth(`${b}${path}`, readAuth, ticketQ), { cache: 'no-store' } as any)
    .then((r) => (r.ok ? r.json() : null)).catch(() => null), [b, readAuth, ticketQ]);
  const getText = useCallback((f: string) => fetch(withReadAuth(`${b}/vibeserver/gallery/file/${encodeURIComponent(f)}`, readAuth, ticketQ), { cache: 'no-store' } as any)
    .then((r) => (r.ok ? r.text() : null)).catch(() => null), [b, readAuth, ticketQ]);
  const showRef = useRef<(it: GalleryItem) => void>(() => {});
  const openAmRow = useCallback((r: HistRow) => {
    showRef.current({ f: r.f!, k: r.k || 'ft8', o: r.o || 'background', t: r.t || r.h, hz: r.hz || 0, m: '', d: '', p: '', r: '',
                      title: amRowTitle(r), bytes: 0 } as unknown as GalleryItem);
  }, []);
  useEffect(() => {
    if (!visible || !onShipMap || page !== 1 || (kind !== '' && kind !== 'dsc')) { setDscSum(null); return; }
    let live = true;
    fetch(withReadAuth(`${b}/vibeserver/gallery.json?kind=dsc&limit=300`, readAuth, ticketQ), { cache: 'no-store' } as any)
      .then((r) => (r.ok ? r.json() : null)).then((j) => { if (live) setDscSum(dscGalSummary(dscPinsFromGallery(j))); }).catch(() => {});
    return () => { live = false; };
  }, [visible, kind, page, b, readAuth, !!onShipMap]);   // eslint-disable-line react-hooks/exhaustive-deps
  const fileUrl = (it: GalleryItem) => withReadAuth(`${b}/vibeserver/gallery/file/${encodeURIComponent(it.f)}`, readAuth, ticketQ);
  /* ★★★ 12-14 WHAT THE USER TAKES AWAY carries the READ auth only, never the owner's admin ticket — the web's galUrl rule
   *  (main.ts). A URL handed to the system browser or the share sheet leaves the app: history, a shared link, a server log
   *  elsewhere. In-app fetches (the list, the picture shown, the cache download below) keep the ticket. */
  const takeUrl = (url: string) => withReadAuth(url, readAuth);
  /* ★★ 12-14 OPEN / SAVE under the ITEM'S NAME (the web's <a download>: it.dn, "… aligned", "… rotated 90", "… SNR strip",
   *  "Sky plot.png"). iOS / Mac: downloaded into the cache dir and handed to the share sheet as a file (Save to Files,
   *  Photos, AirDrop — DecoderImageCanvas.save's reason). Android's share sheet ignores `url`, and a failed download
   *  anywhere, falls back to the system browser on the ticket-free URL (the server's Content-Disposition names it dn). */
  const saveOut = async (path: string, extra: (u: string) => string, name: string) => {
    if (Platform.OS === 'ios') {
      let uri = '';
      try {
        const f = new File(Paths.cache, galleryFileSafe(name));
        uri = (await File.downloadFileAsync(extra(withReadAuth(path, readAuth, ticketQ)), f, { idempotent: true })).uri;
      } catch { uri = ''; }
      if (uri) { try { await Share.share({ url: uri } as any, { subject: name } as any); } catch {} return; }
    }
    void Linking.openURL(extra(takeUrl(path))).catch(() => {});
  };
  /* ★ MAP: every day card of the band still in the gallery (the web's ismGalMapOpen — at most 31, one fetch at a time),
   *  merged; the screen's time filter picks. Today's card is offered for a refresh each minute (it is rewritten that often
   *  while ISM runs). */
  const nodesMap = async (it: GalleryItem) => {
    try {
      const band = ismNodeCardBand(it.s);
      let cards: GalleryItem[] = [];
      try {
        const l = await fetch(withReadAuth(`${b}/vibeserver/gallery.json?kind=ism&limit=1000`, readAuth, ticketQ), { cache: 'no-store' } as any);
        const j = l.ok ? await l.json() as { items?: GalleryItem[] } : {};
        cards = (j.items ?? []).filter((c) => ismIsNodeCard(c) && ismNodeCardBand(c.s) === band).sort((x, y) => y.t - x.t).slice(0, 31);
      } catch { /* the one pressed, below */ }
      if (!cards.some((c) => c.f === it.f)) cards.unshift(it);
      const per = new Map<string, IsmGalNode[]>();
      let rx: { lat: number; lon: number } | null = null;
      const one = async (c: GalleryItem) => {
        const r = await fetch(fileUrl(c), { cache: 'no-store' } as any);
        if (!r.ok) return false;
        const p = ismNodesParse(await r.text(), c.t, Math.floor(Date.now() / 1000));
        per.set(c.f, p.nodes); rx = rx ?? p.rx;
        return true;
      };
      for (const c of cards) await one(c).catch(() => false);
      if (!per.size) { setNote('This item is no longer on the server (the gallery is full and keeps the newest).'); return; }
      const merged = () => ismGalMerge([...per.values()], Math.floor(Date.now() / 1000));
      const today = cards.find((c) => Math.floor(c.t / 86400) === Math.floor(Date.now() / 86400000));
      const days = new Set(cards.map((c) => Math.floor(c.t / 86400))).size;
      onNodesMap?.(`LoRa nodes heard · ${band} MHz · ${days} ${days === 1 ? 'day' : 'days'} in the gallery`, merged(), rx,
                   today ? async () => ((await one(today).catch(() => false)) ? merged() : null) : null);
    } catch { setNote('Could not reach the server.'); }
  };
  const isImage = (it: GalleryItem) => /\.(png|jpg)$/i.test(it.f);   // ★ V12 balloons: SSDV pictures are JPEGs
  /* ★★ V12 METEOR LRPT's MAP OUTLINE (docs/v12/LRPT-MAP-OVERLAY.md): the open picture's outline, fetched from the item its
   *  "geo" names, drawn as an SVG over the plain picture while the viewer's switch is ON (one choice with the live picture
   *  and the SATELLITE box; OFF until switched). OPEN / SAVE follows the switch (?outline=1 = the server's burnt-in copy).
   *  No key without an outline; a pass that failed its checks says why; an older picture shows nothing extra. */
  const ol = useLrptOutline();
  const [openOutline, setOpenOutline] = useState<Outline | null>(null);
  const [imgW, setImgW] = useState(0);
  const openOl = open ? outlineOfItem(open) : { geo: '', why: '' };
  useEffect(() => {
    setOpenOutline(null);
    if (!open || !isImage(open) || !openOl.geo) return;
    let live = true;
    fetch(withReadAuth(`${b}/vibeserver/gallery/file/${encodeURIComponent(openOl.geo)}`, readAuth, ticketQ), { cache: 'no-store' } as any)
      .then((r) => (r.ok ? r.text() : null)).then((t) => { if (live && t) setOpenOutline(parseOutline(t)); }).catch(() => {});
    return () => { live = false; };
  }, [open, b, readAuth, openOl.geo]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ beta98 THE PASS RECORD (services/constellation.ts): a METEOR pass's signal timeline + constellation snapshots, from
   *  the record item its "hl" names — above the picture, or above the short report of a pass with no picture. */
  const [passRec, setPassRec] = useState<PassRecord | null>(null);
  const [recW, setRecW] = useState(0);
  const openHl = open ? passRecordOfItem(open as { hl?: unknown }) : '';
  useEffect(() => {
    setPassRec(null);
    if (!openHl) return;
    let live = true;
    fetch(withReadAuth(`${b}/vibeserver/gallery/file/${encodeURIComponent(openHl)}`, readAuth, ticketQ), { cache: 'no-store' } as any)
      .then((r) => (r.ok ? r.text() : null)).then((t) => { if (live && t) setPassRec(parsePassRecord(t)); }).catch(() => {});
    return () => { live = false; };
  }, [openHl, b, readAuth]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ beta98 the open item's record, and for a picture its drawn height (the strip beside it is exactly as tall: the box
   *  takes the picture's OWN aspect ratio, so the picture fills it with no letterbox and the strip lines up line for line). */
  const openQ = useMemo(() => (open ? captureOf(open) : null), [open]);
  const [imgAR, setImgAR] = useState<number | null>(null);
  const [imgH, setImgH] = useState(0);
  const [capAt, setCapAt] = useState('');
  const [panelW, setPanelW] = useState(320);
  const rot = open && galleryRotOk(open.f, { rot: rotServer }) ? galleryRotOf(rots, open.f) : 0;   // ★★ b101
  // ★★ b101 the chart's shift + slant: `al` at once (the readout), `alShown` once the presses settle (one fetch a run)
  const alOk = !!open && galleryAlignOk(open, { al: alServer });
  const al = alOk && open ? galleryAlignOf(aligns, open.f) : GALLERY_ALIGN_NONE;
  const [alShown, setAlShown] = useState<{ f: string; a: GalleryAlign }>({ f: '', a: GALLERY_ALIGN_NONE });
  useEffect(() => {
    if (!open) return;
    const f = open.f;
    const t = setTimeout(() => setAlShown({ f, a: al }), alShown.f === f ? GALLERY_ALIGN_SETTLE_MS : 0);
    return () => clearTimeout(t);
  }, [al.s, al.k, open?.f]);   // eslint-disable-line react-hooks/exhaustive-deps
  // a chart just opened is shown with its remembered shift at once; later presses wait for the settle
  const alUse = !alOk || !open ? GALLERY_ALIGN_NONE : alShown.f === open.f ? alShown.a : al;
  const openUrl = open ? galleryAlignUrl(fileUrl(open), alUse) : '';
  const openPath = open ? `${b}/vibeserver/gallery/file/${encodeURIComponent(open.f)}` : '';   // ★ 12-14 saveOut adds the auth
  const picUrl = open ? galleryRotUrl(openUrl, rot) : '';
  useEffect(() => {
    setImgAR(null); setCapAt('');
    if (!open || !isImage(open)) return;
    let live = true;
    Image.getSize(picUrl, (w, h) => { if (live && w > 0 && h > 0) setImgAR(w / h); }, () => {});
    return () => { live = false; };
  }, [open, picUrl]);   // eslint-disable-line react-hooks/exhaustive-deps
  const stripOn = !!open && isImage(open) && !!openQ?.strip && !rot;
  const picAR = imgAR ?? (openOutline && !rot ? openOutline.w / openOutline.h : null);
  const show = async (it: GalleryItem) => {
    setOpen(it); setText(''); setTextOk(false);
    if (isImage(it)) return;
    try {
      const r = await fetch(fileUrl(it), { cache: 'no-store' } as any);
      setText(r.ok ? await r.text() : 'This item is no longer on the server (the gallery is full and keeps the newest).');
      setTextOk(r.ok);
    } catch { setText('Could not reach the server.'); }
  };
  showRef.current = (it) => { void show(it); };
  // ★ Whether to draw TRANSLATE for the item now open — worked out once its text is here.
  useEffect(() => {
    setTrPlan(null); setTrText(null); setShowTr(false); setTrBusy(false); setTrNote('');
    if (!open || !textOk || !text || isImage(open) || isMeshLog(open)) return;   // ★★ b98 a mesh log is a list (no TRANSLATE key)
    let dead = false;
    void planGalleryTranslate(text, open.k, open.title, translateTo).then((pl) => { if (!dead && pl) setTrPlan(pl); }).catch(() => {});
    return () => { dead = true; };
  }, [open, text, textOk, translateTo]);
  const onTranslate = async () => {
    if (!trPlan || trBusy) return;
    if (trText != null) { setShowTr(v => !v); return; }
    setTrBusy(true); setTrNote('');
    const r = await runGalleryTranslate(trPlan);
    setTrBusy(false);
    if (!r.ok) { setTrNote(r.note); return; }
    setTrText(r.text); setShowTr(true);
    setTrNote(r.note);
  };
  /* ★★ 2026-11-24 THE SKY PLOT (docs/v12/SKY-PLOT.md): a standing row on page 1 of ALL / ORBCOMM once the server holds
   *  dots (no dead row); SKY PLOT opens the dome — the radio chips when 2+ radios hold dots (a sky plot is about an AERIAL,
   *  so it opens on THIS radio when it is one of them), the summary, and OPEN / SAVE for the server's own PNG. */
  const [skyRow, setSkyRow] = useState<string | null>(null);
  const [skyOpen, setSkyOpen] = useState(false);
  const [skyRadio, setSkyRadio] = useState<string | null>(null);   // null = not chosen yet: this radio when it is a choice
  const [sky, setSky] = useState<SkyPlotData | null>(null);
  const [skyNote, setSkyNote] = useState('');
  const [skyMode, setSkyMode] = useState<SkyMode>('auto');   // ★★★ beta94 AUTO / TRACKS / HEATMAP
  const [skyScope, setSkyScope] = useState<SkyScope>('all');   // ★★ 12-16 MOST RECENT / ALL — never saved
  const [skySel, setSkySel] = useState<SkySel>(SKY_SEL_ALL);   // ★★★ b100 every bird by default; the chips narrow it
  useEffect(() => {
    if (!visible || page !== 1 || !SKY_KINDS.includes(kind)) { setSkyRow(null); return; }
    let live = true;
    fetch(withReadAuth(`${b}${skyPlotQuery('all')}`, readAuth, ticketQ), { cache: 'no-store' } as any)   // ★★★ b100 every bird's
      .then((r) => (r.ok ? r.json() : null)).then((j) => {
        const d = parseSkyPlotJson(j);
        if (live) setSkyRow(d && d.dots.length ? [skySourcesLine(d.dots), skySummaryFor('auto', d.cells, d.dots, Date.now() / 1000, d.truncated)].filter(Boolean).join(' · ') : null);
      }).catch(() => { if (live) setSkyRow(null); });
    return () => { live = false; };
  }, [visible, kind, page, b, readAuth]);
  useEffect(() => {
    if (!visible || !skyOpen) return;
    let live = true;
    setSkyNote('');
    const pick = skyRadio ?? radioNow;
    fetch(withReadAuth(`${b}${skyPlotQuery(skySelKind(skySel), pick, 0, 0, false, 'auto', false, { band: skySel.band })}`, readAuth, ticketQ), { cache: 'no-store' } as any)
      .then((r) => (r.ok ? r.json() : null)).then((j) => {
        if (!live) return;
        const d = parseSkyPlotJson(j);
        if (!d) { setSky(null); setSkyNote(String((j as any)?.error || 'The sky plot could not be read.')); return; }
        // ★ the chips: this radio first time when it is one of them; a pick no longer offered → every radio
        const ok = (id: string) => !!d.radios && d.radios.some((x) => x.id === id);
        if (skyRadio == null && pick && !ok(pick) && d.radios) { setSkyRadio(''); return; }
        if (skyRadio && !ok(skyRadio)) { setSkyRadio(''); return; }
        const v = skySelValid(skySel, d.sources);   // ★★★ b100 a chip the store no longer holds → every source
        if (d.sources.length && (v.kind !== skySel.kind || v.band !== skySel.band)) { setSkySel(v); return; }
        setSky(d);
      }).catch(() => { if (live) setSkyNote('Could not reach the server.'); });
    return () => { live = false; };
  }, [visible, skyOpen, skyRadio, radioNow, b, readAuth, skySel.kind, skySel.band]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { if (!visible) { setSkyOpen(false); setSkyRadio(null); setSky(null); } }, [visible]);
  const skyPick = sky?.radios ? (skyRadio ?? radioNow) : '';
  const skyPngPath = `${b}${skyPlotQuery(skySelKind(skySel), skyRadio ?? radioNow, 0, 0, true, skyMode, false, { band: skySel.band })}`;
  const skyNow = Math.floor(Date.now() / 10000) * 10;
  const close = () => { setOpen(null); setSkyOpen(false); onClose(); };

  /* ── ★★★ b101 THE OWNER'S CLEAN-UP ─────────────────────────────────────────────────────────────────────────────────── */
  // ★ Is there an admin password to sign in with? One small read per opening (the web's /vibeserver.json "admin"); the
  //   screen's hint and a ticket already held answer without it. No password = no key (never a dead control).
  useEffect(() => {
    if (!visible) return;
    let live = true;
    fetch(`${b}/vibeserver.json`, { cache: 'no-store' } as any).then((r) => (r.ok ? r.json() : null))
      .then((j) => { if (live) setSrvAdmin(j?.admin === true); }).catch(() => {});
    return () => { live = false; };
  }, [visible, b]);
  // ★ Closing the gallery ends its own session: managing off, its ticket dropped (the screen's stays as it was).
  useEffect(() => {
    if (visible) return;
    setManaging(false); setSelfTicket(''); setPwOpen(false); setPw(''); setPwMsg('');
    setSelecting(false); setSel(new Set()); setAdminMsg(''); setBusy(false);
  }, [visible]);
  // ★ A held ticket lapsing (the screen signed out) takes managing with it.
  useEffect(() => { if (!ticketQ) { setManaging(false); setSelecting(false); setSel(new Set()); } }, [ticketQ]);
  // ★ The gallery's own ticket renews while held (a long clean-up) — a ticket is its own proof (adminOkFor).
  useEffect(() => {
    if (!selfTicket || !visible) return;
    const t = setInterval(() => {
      fetch(`${b}/vibeserver/admin-ticket?${selfTicket}`, { cache: 'no-store' } as any)
        .then((r) => (r.ok ? r.json() : null))
        .then((j) => { const tk = j?.ticket ? `vs_admin_ticket=${encodeURIComponent(String(j.ticket))}` : ''; if (tk) setSelfTicket(tk); })
        .catch(() => {});
    }, 4 * 60 * 1000);
    return () => clearInterval(t);
  }, [selfTicket, visible, b]);
  // ★ A new filter is a new set of rows — what was ticked under the old one is let go.
  const filterQ = galleryFilterQuery({ kind, radio, range, qfOk, qf, complete, noLoss, view, dxOk, findOk }) + (sumOk ? '&nosum=1' : '');   // ★★ 12-14 as the list shows
  useEffect(() => { setSel(new Set()); setAdminMsg(''); }, [filterQ]);
  const adminKeyPress = () => {
    if (managing) {   // ★ leaving: a ticket only the gallery took goes with it
      setManaging(false); setSelecting(false); setSel(new Set()); setAdminMsg(''); setSelfTicket('');
      return;
    }
    if (ticketQ) { setManaging(true); setPwOpen(false); return; }
    setPwOpen((v) => !v); setPwMsg('');
  };
  const adminSignIn = async () => {
    if (pwBusy) return;
    if (!pw) { setPwMsg('Enter the admin password.'); return; }
    setPwBusy(true); setPwMsg('Checking…');
    try {
      // ★ The challenge and the ticket from ONE base: the nonce store is per process (8e7ad2cda — "admin ticket refused")
      const q = await resolveVibeAdminAuth(b, pw).catch(() => '');
      if (!q) { setPwMsg('This server has no admin password set, or did not answer.'); return; }
      const r = await fetch(`${b}/vibeserver/admin-ticket?${q.replace(/^&/, '')}`, { cache: 'no-store' } as any);
      if (!r.ok) { setPwMsg(galleryTicketError(r.status)); return; }
      const j = await r.json().catch(() => null);
      const tk = j?.ticket ? `vs_admin_ticket=${encodeURIComponent(String(j.ticket))}` : '';
      if (!tk) { setPwMsg('The server issued no admin session.'); return; }
      setPw('');   // ★ never left in the box
      setSelfTicket(tk); setManaging(true); setPwOpen(false); setPwMsg('');
    } catch { setPwMsg('Could not reach the server.'); }
    finally { setPwBusy(false); }
  };
  const post = async (query: string, body?: string): Promise<{ ok: boolean; j: any; err: string }> => {
    if (!ticketQ) return { ok: false, j: null, err: GALLERY_SIGNIN_ENDED };
    try {
      const r = await fetch(`${b}/vibeserver/gallery/delete?${query ? `${query}&` : ''}${ticketQ}`,
                            { method: 'POST', cache: 'no-store', body: body ?? '', headers: { 'Content-Type': 'text/plain' } } as any);
      const j = await r.json().catch(() => null);
      if (r.ok && j?.ok) return { ok: true, j, err: '' };
      return { ok: false, j, err: galleryDeleteError(r.status, j) };
    } catch { return { ok: false, j: null, err: galleryDeleteError(0, null) }; }
  };
  const ask = (title: string, msg: string, go: () => void) =>
    appAlert(title, msg, [{ text: 'Cancel', style: 'cancel' }, { text: 'Delete', style: 'destructive', onPress: go }]);
  const itemName = (it: GalleryItem) => (isMeshLog(it) ? meshLogTitle(it, Date.now() / 1000) : galleryTitleText(it.title, it.dx) || it.k.toUpperCase());
  const deleteOne = (it: GalleryItem) => {
    if (busy || !adminOn) return;
    ask('Delete this item from the server?', `${itemName(it)} · ${galleryWhen(it.t)} · ${size(it.bytes)}\n\nIt cannot be undone. Nobody listening is affected.`, () => {
      void (async () => {
        setBusy(true);
        const r = await post('', `${it.f}\n`);
        setBusy(false);
        if (!r.ok) { appAlert('Not deleted', r.err); return; }
        setSel((s0) => { const x = new Set(s0); x.delete(it.f); return x; });
        setOpen(null);
        await load();
        setAdminMsg(r.j?.removed ? `Deleted: ${itemName(it)}.` : 'That item had already gone.');
      })();
    });
  };
  const toggleSel = (f: string) => setSel((s0) => { const x = new Set(s0); if (x.has(f)) x.delete(f); else x.add(f); return x; });
  const deleteSelected = () => {
    if (busy || !adminOn || !sel.size) return;
    const names = Array.from(sel), count = names.length;
    ask(`Delete ${count.toLocaleString('en-GB')} selected item${count === 1 ? '' : 's'} from the server?`, 'It cannot be undone. Nobody listening is affected.', () => {
      void (async () => {
        setBusy(true);
        const r = await galleryDeleteNames(names, post, (done, of) => setAdminMsg(`Deleting… ${done.toLocaleString('en-GB')} of ${of.toLocaleString('en-GB')}`));
        setBusy(false);
        if (!r.err) { setSel(new Set()); setSelecting(false); }
        await load();
        setAdminMsg(galleryDeletedWords(r.removed, size(r.bytes), r.err));
      })();
    });
  };
  const deleteAllShown = async () => {
    if (busy || !adminOn) return;
    setBusy(true); setAdminMsg('Counting…');
    const c = await post(`all=1&${filterQ}&dry=1`);
    setBusy(false);
    if (!c.ok) { setAdminMsg(c.err); return; }
    const count = Number(c.j?.matched) || 0, until = Number(c.j?.until) || 0;
    if (!count || !until) { setAdminMsg('Nothing to delete — the filters show no items.'); return; }
    const radioRow = radio && radios ? radios.find((x) => x.id === radio) : null;
    const words = galleryFilterWords({ kindLabel: kind ? KINDS.find((k) => k.id === kind)?.label || kind.toUpperCase() : '',
                                       radioLabel: radioRow ? radioChipLabel(radioRow) : '', range, rangeOk, qfOk, qf, complete, noLoss, view, dxOk, findOk });
    setAdminMsg('');
    ask('Delete everything shown?', galleryDeleteAllConfirm(count, words, size(Number(c.j?.bytes) || 0)), () => {
      void (async () => {
        setBusy(true);
        const r = await galleryDeleteAll(filterQ, until, post, (done) => setAdminMsg(`Deleting… ${done.toLocaleString('en-GB')} of ${count.toLocaleString('en-GB')}`));
        setBusy(false); setSel(new Set());
        await load();
        setAdminMsg(galleryDeletedWords(r.removed, size(r.bytes), r.err));
      })();
    });
  };
  const selOn = adminOn && selecting;
  /* ★★ 12-14 the two tabs that are not a list: AMATEUR SPOTS (on a server that sends the summaries as a history) and PSK
   *  REPORTER. Neither has the radio, quality, DX or order keys, the clean-up bar or pages (none of them applies); AMATEUR
   *  SPOTS keeps the time range and the search (they narrow its history). */
  const amTab = kind === AM_KIND && sumOk, pskTab = kind === PSKR_KIND, tabView = amTab || pskTab;
  const tabActive = visible && !open && !skyOpen && !liveRow;

  return (
    <Modal visible={visible} animationType="fade" transparent onRequestClose={() => (open ? setOpen(null) : liveRow ? setLiveRow(null) : close())}>
      <View style={s.scrim}>
        <SafeAreaView style={s.panel} edges={['top', 'bottom']}>
          <View style={s.head}>
            <Text style={s.title}>GALLERY</Text>
            <View style={{ flexDirection: 'row' }}>
              {open && trPlan && (
                <TouchableOpacity onPress={() => { void onTranslate(); }} style={[s.key, showTr && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}
                                  accessibilityRole="button" accessibilityState={{ busy: trBusy, selected: showTr }}
                                  accessibilityLabel={showTr ? 'Show the original' : `Translate from ${langName(trPlan.source)}`}>
                  <Text style={[s.keyText, showTr && { color: pt.ink.selected }]}>{trBusy ? 'TRANSLATING…' : showTr ? 'ORIGINAL' : 'TRANSLATE'}</Text>
                </TouchableOpacity>
              )}
              {/* ★★★ b101 the gallery's own ADMIN key, small, beside CLOSE — only where there is an admin password */}
              {keyAvail && (
                <TouchableOpacity onPress={adminKeyPress} accessibilityRole="button" accessibilityState={{ selected: managing }}
                                  accessibilityLabel={managing ? 'Managing this gallery — press to leave admin mode' : 'Manage this gallery (delete items) — needs the admin password'}
                                  style={[s.key, managing && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                  <Text style={[s.keyText, managing && { color: pt.ink.selected }]}>{managing ? 'MANAGING' : 'ADMIN'}</Text>
                </TouchableOpacity>
              )}
              <TouchableOpacity onPress={open ? () => setOpen(null) : liveRow ? () => setLiveRow(null) : skyOpen ? () => setSkyOpen(false) : close} style={s.key} accessibilityRole="button">
                <Text style={s.keyText}>{open || skyOpen || liveRow ? '‹ BACK' : 'CLOSE'}</Text>
              </TouchableOpacity>
            </View>
          </View>
          {/* ★★★ b101 the admin password, asked in the gallery itself (a ticket of its own — nothing connects) */}
          {pwOpen && !managing && (
            <View style={{ marginBottom: 8 }}>
              <View style={{ flexDirection: 'row', alignItems: 'center' }}>
                <TextInput value={pw} onChangeText={(t) => { setPw(t); setPwMsg(''); }} placeholder="Admin password"
                           placeholderTextColor={pt.ink.textFaint} secureTextEntry autoCapitalize="none" autoCorrect={false}
                           returnKeyType="go" onSubmitEditing={() => { void adminSignIn(); }}
                           accessibilityLabel="Admin password, to manage this gallery"
                           style={[s.pwInput, { color: pt.ink.text, borderColor: pt.ink.keyBorder }]} />
                <TouchableOpacity onPress={() => { void adminSignIn(); }} disabled={pwBusy} accessibilityRole="button" style={[s.key, { marginBottom: 0 }]}>
                  <Text style={s.keyText}>{pwBusy ? '…' : 'SIGN IN'}</Text>
                </TouchableOpacity>
                <TouchableOpacity onPress={() => { setPw(''); setPwOpen(false); setPwMsg(''); }} accessibilityRole="button" style={[s.key, { marginBottom: 0 }]}>
                  <Text style={s.keyText}>CANCEL</Text>
                </TouchableOpacity>
              </View>
              {!!pwMsg && <Text style={s.dim} accessibilityLiveRegion="polite">{pwMsg}</Text>}
            </View>
          )}
          {open && (
            <View style={{ flex: 1 }}>
              <Text style={s.meta}>
                {`${isMeshLog(open) ? meshLogTitle(open, Date.now() / 1000, true) : galleryTitleText(open.title, open.dx)} · ${galleryFreq(open.hz)}${open.m ? ` ${open.m.toUpperCase()}` : ''} · ${galleryWhen(open.t)} · `
                 + galleryOriginWords(open)
                 + (open.partial ? ' · PARTIAL' : '')}
                {(() => { const c = galleryDistChip(open.dx, dxKm); return c ? (c.dx ? <Text style={s.dxTag}>{` ${c.text} `}</Text> : <Text style={s.tag}>{`  ${c.text}`}</Text>) : null; })()}
              </Text>
              {/* ★★ beta98 WAS IT THE SIGNAL OR US? the verdict, DETAILS (figures, the SNR over time, what the colours mean) */}
              <View onLayout={(e) => setPanelW(e.nativeEvent.layout.width)}>
                <CaptureVerdict q={openQ} origin={galleryOriginTag(open)} originStyle={s.tag} color={pt.ink.text} dim={pt.ink.textDim} keyStyle={s.key} keyText={s.keyText} width={panelW} />
                {!!capAt && <Text style={s.meta}>{capAt}</Text>}
              </View>
              {isMeshLog(open) && textOk ? (
                <MeshLogView item={open} body={text} pt={pt}
                             readItem={async (f) => { try { const r = await fetch(withReadAuth(`${b}/vibeserver/gallery/file/${encodeURIComponent(f)}`, readAuth, ticketQ), { cache: 'no-store' } as any); return r.ok ? await r.text() : null; } catch { return null; } }}
                             listItems={async () => { const r = await fetch(withReadAuth(`${b}/vibeserver/gallery.json?kind=meshlog&limit=60`, readAuth, ticketQ), { cache: 'no-store' } as any);
                                                      const j = r.ok ? await r.json() : null; return Array.isArray(j?.items) ? j.items : []; }} />
              ) : isTlmPass(open) && tlmPass ? (
                <ScrollView style={s.textBox} contentContainerStyle={scrollLane}>
                  <TlmCharts pass={tlmPass} live={false} across={tlmAcross}
                             ink={{ text: pt.ink.text, muted: pt.ink.textDim, line: pt.gold.readout, grid: pt.ink.divider }} />
                </ScrollView>
              ) : isImage(open) ? (
                <ScrollView style={{ flex: 1 }} contentContainerStyle={[scrollLane, { alignItems: 'center' }]} maximumZoomScale={4}>
                  {!!passRec && <View style={{ alignSelf: 'stretch' }} onLayout={(e) => setRecW(e.nativeEvent.layout.width)}><PassRecordView rec={passRec} width={recW || 320} /></View>}
                  {!openOl.geo && !!openOl.why && <Text style={s.meta}>{outlineWhyLine(openOl.why)}</Text>}
                  {/* ★★ beta98 the strip down the LEFT, as tall as the picture is drawn (the box keeps the picture's own shape) */}
                  <View style={[{ width: '100%' }, stripOn && { paddingLeft: stripOn && captureHasActivity(openQ) ? 17 : 11 }]}>
                  <CaptureStrip q={stripOn ? openQ : null} height={imgH} onPick={setCapAt} />
                  {/* ★★ b101 the ACTIVITY BAR beside the strip: where the radar canceller worked (teal on an older item: the removed tracking filter) */}
                  <CaptureActivity q={stripOn ? openQ : null} height={imgH} onPick={setCapAt} />
                  <View style={[s.imageBox, picAR ? { aspectRatio: picAR } : null]}
                        onLayout={(e) => { setImgW(e.nativeEvent.layout.width); setImgH(e.nativeEvent.layout.height); }}>
                    <Image source={{ uri: picUrl }} style={[s.image, picAR ? { aspectRatio: picAR } : null]} resizeMode="contain" />
                    {!!openOutline && ol.on && !rot && (
                      <Svg style={StyleSheet.absoluteFill} viewBox={`0 0 ${openOutline.w} ${openOutline.h}`} preserveAspectRatio="none" pointerEvents="none">
                        {!!openOutline.grid && <SvgPath d={openOutline.grid} stroke={OUTLINE_INK.grid} strokeWidth={1} vectorEffect="non-scaling-stroke" strokeDasharray="4 3" fill="none" />}
                        {!!openOutline.border && <SvgPath d={openOutline.border} stroke={OUTLINE_INK.border} strokeWidth={1.2} vectorEffect="non-scaling-stroke" fill="none" />}
                        {!!openOutline.lake && <SvgPath d={openOutline.lake} stroke={OUTLINE_INK.lake} strokeWidth={1.2} vectorEffect="non-scaling-stroke" fill="none" />}
                        {!!openOutline.coast && <SvgPath d={openOutline.coast} stroke={OUTLINE_INK.coast} strokeWidth={1.4} vectorEffect="non-scaling-stroke" fill="none" />}
                        {openOutline.labels.map((l, i) => {
                          const fs = outlineLabelSize(imgW > 0 ? imgW / openOutline.w : 0.4);
                          return <SvgText key={i} x={l.x + fs * 0.3} y={l.y + fs * 1.1} fontSize={fs} fill={OUTLINE_INK.grid}
                                          stroke={OUTLINE_INK.shade} strokeWidth={fs * 0.12}>{l.text}</SvgText>;
                        })}
                      </Svg>
                    )}
                  </View>
                  </View>
                </ScrollView>
              ) : (
                <>
                  {(showTr || !!trNote) && (
                    <Text style={s.trNote}>
                      {(showTr && trPlan ? galleryTranslateBanner(trPlan) : '')
                       + (showTr && trNote ? ' · ' : '') + trNote}
                    </Text>
                  )}
                  {/* ★★ beta96 a NAVTEX message: its quality bar and SNR timeline (the file's head says the figures in
                      words), and the strip down the left of the text — over the file as received, not a translation */}
                  {!!passRec && <View onLayout={(e) => setRecW(e.nativeEvent.layout.width)}><PassRecordView rec={passRec} width={recW || 320} /></View>}
                  {open.k === 'navtex' && !!text && (
                    <NavtexQualityRow split={splitOfItem(open)} snr={snrOfItem(open)} color={pt.ink.textDim} words={false} />
                  )}
                  <ScrollView style={s.textBox} contentContainerStyle={scrollLane}>
                    {(() => {
                      const shown = (showTr && trText != null ? trText : text) || 'Loading…';
                      const q = open.k === 'navtex' && shown === text && textOk ? snrOfItem(open) : null;
                      const base = q ? fileTextBase(text) : -1, from = q ? fileBodyStart(text) : -1;
                      // ★ beta96 a day log's kept SNRs as chips (the file as received, never a translation)
                      if (!q && shown === text && textOk && SNR_LOG_MODE[open.k]) return <SnrLogText text={shown} kind={open.k} selectable style={s.mono} />;
                      return <SnrStripText text={shown} selectable style={s.mono}
                                           ranges={q && base >= 0 && from >= 0 ? snrRanges(q, base, text.length, from) : null} />;
                    })()}
                  </ScrollView>
                </>
              )}
              <View style={{ flexDirection: 'row', flexWrap: 'wrap', marginTop: 8 }}>
                {/* ★★★ b101 the owner's DELETE for this item (managing only) */}
                {adminOn && (
                  <TouchableOpacity onPress={() => deleteOne(open)} disabled={busy} accessibilityRole="button"
                                    accessibilityLabel="Delete this item from the server"
                                    style={[s.key, s.danger, { alignSelf: 'flex-start' }]}>
                    <Text style={[s.keyText, s.dangerText]}>{busy ? 'DELETING…' : 'DELETE'}</Text>
                  </TouchableOpacity>
                )}
                <TouchableOpacity onPress={() => { void saveOut(openPath, (u) => galleryRotUrl(outlineDownloadUrl(galleryAlignUrl(u, alUse), ol.on, !!openOutline), rot),
                                                                  galleryPicName(open.dn || open.f, alUse, rot)); }}
                                  style={[s.key, { alignSelf: 'flex-start' }]} accessibilityRole="button"
                                  accessibilityLabel={openOutline && ol.on ? 'Open or save the picture with its map outline' : undefined}>
                  <Text style={s.keyText}>OPEN / SAVE</Text>
                </TouchableOpacity>
                {/* ★★ b101 ROTATE — beside OPEN / SAVE, which then saves the picture turned */}
                {isImage(open) && galleryRotOk(open.f, { rot: rotServer }) && (
                  <TouchableOpacity onPress={() => turnOpen(open.f, rot)} accessibilityRole="button"
                                    accessibilityLabel={`Rotate the picture 90 degrees clockwise (now ${rot} degrees)`}
                                    style={[s.key, { alignSelf: 'flex-start' }, !!rot && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                    <Text style={[s.keyText, !!rot && { color: pt.ink.selected }]}>{galleryRotLabel(rot)}</Text>
                  </TouchableOpacity>
                )}
                {/* ★★ beta98 the picture WITH its SNR strip down the left — the server draws it (?strip=1) */}
                {!!open.f && isImage(open) && !!openQ?.strip && /\.png$/i.test(open.f) && (
                  <TouchableOpacity onPress={() => { void saveOut(openPath, (u) => { const a = galleryAlignUrl(u, alUse); return galleryRotUrl(`${a}${a.includes('?') ? '&' : '?'}download=1&strip=1`, rot); },
                                                                    galleryStripName(open.dn || open.f, rot)); }}
                                    style={[s.key, { alignSelf: 'flex-start' }]} accessibilityRole="button"
                                    accessibilityLabel="Open or save the picture with its SNR strip down the left">
                    <Text style={s.keyText}>OPEN / SAVE WITH STRIP</Text>
                  </TouchableOpacity>
                )}
                {!!openOutline && (
                  <TouchableOpacity onPress={ol.toggle} accessibilityRole="switch" accessibilityState={{ checked: ol.on }}
                                    accessibilityLabel={outlineKeyA11y(ol.on)}
                                    style={[s.key, { alignSelf: 'flex-start' }, ol.on && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                    <Text style={[s.keyText, ol.on && { color: pt.ink.selected }]}>{outlineKeyLabel(ol.on)}</Text>
                  </TouchableOpacity>
                )}
              </View>
              {/* ★★ b101 SHIFT + SLANT on a WEFAX chart: ◀ moves it left round its line, ‹ leans its bottom left */}
              {alOk && (
                <View style={{ flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center' }}>
                  <Text style={[s.keyText, { marginRight: 6, marginBottom: 6, opacity: 0.75 }]}>SHIFT</Text>
                  {([['\u25c0\u25c0', -GALLERY_SHIFT_STEPS[0], 'left'], ['\u25c0', -GALLERY_SHIFT_STEPS[1], 'left'],
                     ['\u25b6', -GALLERY_SHIFT_STEPS[2], 'right'], ['\u25b6\u25b6', -GALLERY_SHIFT_STEPS[3], 'right']] as const).map(([t, d, w]) => (
                    <TouchableOpacity key={`s${t}`} onPress={() => nudgeOpen(open.f, 's', d)} accessibilityRole="button"
                                      accessibilityLabel={`Move the chart ${Math.abs(d)} pixels ${w}`} style={[s.key, { paddingHorizontal: 8 }]}>
                      <Text style={s.keyText}>{t}</Text>
                    </TouchableOpacity>
                  ))}
                  <Text style={[s.keyText, { marginRight: 6, marginBottom: 6, opacity: 0.75 }]}>SLANT</Text>
                  {([['\u00ab', -GALLERY_SLANT_STEPS[0], 'left'], ['\u2039', -GALLERY_SLANT_STEPS[1], 'left'],
                     ['\u203a', -GALLERY_SLANT_STEPS[2], 'right'], ['\u00bb', -GALLERY_SLANT_STEPS[3], 'right']] as const).map(([t, d, w]) => (
                    <TouchableOpacity key={`k${t}`} onPress={() => nudgeOpen(open.f, 'k', d)} accessibilityRole="button"
                                      accessibilityLabel={`Lean the bottom of the chart ${Math.abs(d)} pixels per 1000 lines ${w}`} style={[s.key, { paddingHorizontal: 8 }]}>
                      <Text style={s.keyText}>{t}</Text>
                    </TouchableOpacity>
                  ))}
                  <TouchableOpacity onPress={() => resetOpen(open.f)} disabled={galleryAlignIsNone(al)} accessibilityRole="button"
                                    accessibilityLabel="Back to the chart as saved" style={[s.key, galleryAlignIsNone(al) && { opacity: 0.4 }]}>
                    <Text style={s.keyText}>RESET</Text>
                  </TouchableOpacity>
                  <Text style={[s.meta, { marginBottom: 6 }]}>{galleryAlignLabel(al)}</Text>
                </View>
              )}
            </View>
          )}
          {/* ★★ b101 LIVE NOW: watching one — it becomes the saved item in place when the server keeps it */}
          {liveRow && !open && (
            <View style={{ flex: 1 }} onLayout={(e) => setPanelW(e.nativeEvent.layout.width)}>
              <GalleryLiveView base={b} readAuth={readAuth} ticketQ={ticketQ} row={liveRow} width={panelW}
                               ink={{ text: pt.ink.text, textDim: pt.ink.textDim, border: pt.ink.border }}
                               onSaved={(it) => { setLiveRow(null); setOpen({ ...it, m: '', d: '', p: '', r: '', bytes: 0 } as unknown as GalleryItem); }} />
            </View>
          )}
          {skyOpen && !open && (
            <ScrollView style={{ flex: 1 }} contentContainerStyle={scrollLane}>
              <Text style={s.meta}>{`SKY PLOT · ${skySel.kind === 'all' ? 'EVERY SATELLITE' : skySel.kind.toUpperCase()}`}</Text>
              {!!sky?.radios && (
                <View style={s.filters} accessibilityRole="toolbar" accessibilityLabel="Sky plot: which radio's aerial">
                  {[{ id: '', name: 'ALL RADIOS' } as LogRadio, ...sky.radios].map((r) => (
                    <TouchableOpacity key={r.id || 'allradios'} onPress={() => setSkyRadio(r.id)}
                                      accessibilityRole="button" accessibilityState={{ selected: skyPick === r.id }}
                                      accessibilityLabel={r.id ? `Where ${r.name}'s aerial hears` : 'Every radio on this server — meaningful only when they share an aerial'}
                                      style={[s.key, skyPick === r.id && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                      <Text style={[s.keyText, skyPick === r.id && { color: pt.ink.selected }]}>{r.id ? radioChipLabel(r) : r.name}</Text>
                    </TouchableOpacity>
                  ))}
                </View>
              )}
              {sky ? (<>
                <SkyPlotView dots={sky.dots} ink={pt.ink.text} muted={pt.ink.textDim} maxW={420}
                             cells={sky.cells} mode={skyMode} onMode={setSkyMode} nowSec={skyNow} scope={skyScope} onScope={setSkyScope} gallery
                             sources={sky.sources} sel={skySel} onSel={setSkySel}
                             label="Sky plot: where this aerial hears the satellites" />
                <Text style={[s.dim, { textAlign: 'center' }]}>{[skySummaryFor(skyMode, sky.cells, sky.dots, skyNow, sky.truncated, 0, skyScope, true) || 'No dots for this radio yet.', skySourcesLine(sky.dots)].filter(Boolean).join(' · ')}</Text>
                <Text style={s.dim}>{SKY_PLOT_WHAT}</Text>
                {!!sky.radios && !skyPick && <Text style={s.dim}>Every radio together is only meaningful when they share an aerial.</Text>}
                {/* ★★ 12-16 the server's PNG is the whole history — not offered while MOST RECENT shows one pass */}
                {skyScope === 'all' && (
                <TouchableOpacity onPress={() => { void saveOut(skyPngPath, (u) => u, GALLERY_SKY_NAME); }} style={[s.key, { alignSelf: 'flex-start', marginTop: 8 }]} accessibilityRole="button"
                                  accessibilityLabel="Open the server's own picture of this sky plot">
                  <Text style={s.keyText}>OPEN / SAVE PNG</Text>
                </TouchableOpacity>)}
              </>) : skyNote ? <Text style={s.dim}>{skyNote}</Text> : <ActivityIndicator style={{ marginTop: 24 }} />}
            </ScrollView>
          )}
          {/* ★ The list stays mounted under an open item (display: none), so BACK lands on the same page and scroll. */}
            <View style={open || skyOpen || liveRow ? { display: 'none' } : { flex: 1 }}>
              {/* ★★★ b101 THE CLEAN-UP BAR — managing only (the server refuses everyone else anyway) */}
              {adminOn && !tabView && (
                <View style={[s.adminBar, { borderColor: pt.ink.border }]} accessibilityRole="toolbar" accessibilityLabel="Gallery clean-up">
                  <View style={s.filters}>
                    <Text style={[s.tag, { alignSelf: 'center', marginRight: 8 }]}>ADMIN</Text>
                    <TouchableOpacity onPress={() => { setSelecting((v) => { if (v) setSel(new Set()); return !v; }); }} disabled={busy}
                                      accessibilityRole="button" accessibilityState={{ selected: selecting }}
                                      accessibilityLabel={selecting ? 'Stop selecting — a press opens an item again' : 'Tick items to delete them together'}
                                      style={[s.key, selecting && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                      <Text style={[s.keyText, selecting && { color: pt.ink.selected }]}>{selecting ? 'DONE' : 'SELECT'}</Text>
                    </TouchableOpacity>
                    {selecting && (<>
                      <TouchableOpacity onPress={() => setSel((s0) => { const x = new Set(s0); for (const it of items ?? []) x.add(it.f); return x; })}
                                        disabled={busy} accessibilityRole="button" accessibilityLabel="Tick every item on this page" style={s.key}>
                        <Text style={s.keyText}>SELECT PAGE</Text>
                      </TouchableOpacity>
                      <TouchableOpacity onPress={() => setSel(new Set())} disabled={busy || !sel.size} accessibilityRole="button"
                                        accessibilityLabel="Untick everything" style={[s.key, !sel.size && s.off]}>
                        <Text style={s.keyText}>CLEAR</Text>
                      </TouchableOpacity>
                      <TouchableOpacity onPress={deleteSelected} disabled={busy || !sel.size} accessibilityRole="button"
                                        accessibilityLabel="Delete the ticked items from this server" style={[s.key, s.danger, !sel.size && s.off]}>
                        <Text style={[s.keyText, s.dangerText]}>{`DELETE SELECTED (${sel.size.toLocaleString('en-GB')})`}</Text>
                      </TouchableOpacity>
                    </>)}
                    <TouchableOpacity onPress={() => { void deleteAllShown(); }} disabled={busy || shownTotal === 0} accessibilityRole="button"
                                      accessibilityLabel="Delete every item the filters show — on every page, not just this one"
                                      style={[s.key, s.danger, shownTotal === 0 && s.off]}>
                      <Text style={[s.keyText, s.dangerText]}>DELETE ALL SHOWN</Text>
                    </TouchableOpacity>
                  </View>
                  {!!adminMsg && <Text style={[s.dim, { marginTop: 0 }]} accessibilityLiveRegion="polite">{adminMsg}</Text>}
                </View>
              )}
              <View style={s.filters}>
                {/* ★★ b101 only the kinds this server has (ALL always; an older server: every key), in the fixed order */}
                {KINDS.filter((k) => (k.id === PSKR_KIND ? pskrOn : galleryKindShown(k.id, kinds, sumOk))).map((k) => {
                  const cnt = k.id === PSKR_KIND ? -1 : galleryKindCount(k.id, kinds, sumOk);   // ★★ 12-14 AMATEUR SPOTS counts the summary cards
                  return (
                  <TouchableOpacity key={k.id || 'all'} onPress={() => { setKind(k.id); setPage(1); }}
                                    accessibilityRole="button" accessibilityState={{ selected: kind === k.id }}
                                    accessibilityLabel={cnt > 0 ? `${k.label}, ${galleryCount(cnt)} item${cnt === 1 ? '' : 's'}` : k.label}
                                    style={[s.key, { flexDirection: 'row', alignItems: 'center' }, kind === k.id && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                    {/* ★ V12: the decoder's category glyph before its name (a ship for AIS / DSC / NAVTEX…); ALL has none */}
                    <ModeLabel id={k.id} iconSize={12} color={kind === k.id ? pt.ink.selected : pt.ink.key}
                               style={[s.keyText, kind === k.id && { color: pt.ink.selected }]}>{k.label}</ModeLabel>
                    {cnt > 0 && <Text style={[s.kindN, kind === k.id && { color: pt.ink.selected }]}>{` ${galleryCount(cnt)}`}</Text>}
                  </TouchableOpacity>
                  );
                })}
              </View>
              {!!radios && !tabView && (
                <View style={s.filters} accessibilityRole="toolbar" accessibilityLabel="Filter by radio">
                  {[{ id: '', name: 'ALL RADIOS' } as LogRadio, ...radios].map((r) => (
                    <TouchableOpacity key={r.id || 'allradios'} onPress={() => { setRadio(r.id); setPage(1); }}
                                      accessibilityRole="button" accessibilityState={{ selected: radio === r.id }}
                                      accessibilityLabel={r.id ? `Only what ${r.name} heard` : 'Every radio on this server'}
                                      style={[s.key, radio === r.id && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                      <Text style={[s.keyText, radio === r.id && { color: pt.ink.selected }]}>{r.id ? radioChipLabel(r) : r.name}</Text>
                    </TouchableOpacity>
                  ))}
                </View>
              )}
              {rangeOk && !pskTab && (
                <View style={s.range} accessibilityRole="toolbar" accessibilityLabel="Show what was kept in the last…">
                  {GALLERY_RANGES.map((x, i) => (
                    <TouchableOpacity key={x.id} onPress={() => pickRange(x.id)}
                                      accessibilityRole="button" accessibilityState={{ selected: range === x.id }} accessibilityLabel={x.words}
                                      style={[s.key, s.rangeKey, i === 0 && s.rangeFirst, i === GALLERY_RANGES.length - 1 && s.rangeLast,
                                              range === x.id && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                      <Text style={[s.keyText, range === x.id && { color: pt.ink.selected }]}>{x.label}</Text>
                    </TouchableOpacity>
                  ))}
                </View>
              )}
              {!pskTab && (amTab ? findOk : (findOk || dxOk || snrOk)) && (
                <View style={[s.filters, { alignItems: 'center' }]} accessibilityRole="toolbar" accessibilityLabel="Search the gallery and show distant transmitters">
                  {findOk && (
                    <TextInput value={findText} onChangeText={setFindText} placeholder={amTab ? AM_FIND_PLACEHOLDER : GALLERY_FIND_PLACEHOLDER}
                               placeholderTextColor={pt.ink.textFaint} autoCapitalize="none" autoCorrect={false} returnKeyType="search"
                               clearButtonMode="while-editing" maxLength={80}
                               onSubmitEditing={() => { const f = galleryFindClean(findText); if (f !== find) { setFind(f); setPage(1); } }}
                               accessibilityLabel={amTab ? 'Search the hourly history by band or mode' : 'Search the gallery by station, call sign or frequency'}
                               style={[s.pwInput, s.findInput, { color: pt.ink.text, borderColor: pt.ink.keyBorder }]} />
                  )}
                  {dxOk && !amTab && (
                    <View style={[s.range, { marginBottom: 6, marginRight: 6 }]}>
                      <TouchableOpacity onPress={() => { setDxOn((v) => !v); if (dxOn) setFar(false); setDxMenu(false); setPage(1); }}
                                        accessibilityRole="button" accessibilityState={{ selected: dxOn }}
                                        accessibilityLabel={`Only distant transmitters, at least ${galleryDxStepLabel(dxKm)} away`}
                                        style={[s.key, s.rangeKey, s.rangeFirst, dxOn && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                        <Text style={[s.keyText, dxOn && { color: pt.ink.selected }]}>{dxOn ? galleryDxLabel(dxKm) : 'DX'}</Text>
                      </TouchableOpacity>
                      <TouchableOpacity onPress={() => setDxMenu((v) => !v)} accessibilityRole="button" accessibilityState={{ expanded: dxMenu }}
                                        accessibilityLabel={`How far counts as DX: ${galleryDxStepLabel(dxKm)}. Change it`}
                                        style={[s.key, s.rangeKey, s.rangeLast]}>
                        <Text style={s.keyText}>{`${galleryDxStepLabel(dxKm)} \u25be`}</Text>
                      </TouchableOpacity>
                    </View>
                  )}
                  {dxOk && !amTab && dxMenu && GALLERY_DX_STEPS.map((km) => (
                    <TouchableOpacity key={km} onPress={() => pickDxKm(km)} accessibilityRole="button" accessibilityState={{ selected: dxKm === km }}
                                      accessibilityLabel={`DX means at least ${galleryDxStepLabel(km)}`}
                                      style={[s.key, dxKm === km && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                      <Text style={[s.keyText, dxKm === km && { color: pt.ink.selected }]}>{galleryDxStepLabel(km)}</Text>
                    </TouchableOpacity>
                  ))}
                  {dxOk && !amTab && dxOn && !strong && (
                    <TouchableOpacity onPress={() => { setFar((v) => !v); setPage(1); }} accessibilityRole="button" accessibilityState={{ selected: far }}
                                      accessibilityLabel="The most distant first"
                                      style={[s.key, far && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                      <Text style={[s.keyText, far && { color: pt.ink.selected }]}>{GALLERY_FAR_LABEL}</Text>
                    </TouchableOpacity>
                  )}
                  {snrOk && !amTab && (   // ★★ 12-13 NEWEST | STRONGEST (the hourly history has no order to change: not drawn there) (Stuart: "a button to switch between newest and strongest")
                    <View style={[s.range, { marginBottom: 6, marginRight: 6 }]} accessibilityRole="radiogroup" accessibilityLabel="Order the gallery">
                      {([[false, GALLERY_NEWEST_LABEL, 'Newest first'], [true, GALLERY_STRONGEST_LABEL, GALLERY_STRONGEST_HINT]] as const).map(([v, label, hint], i) => (
                        <TouchableOpacity key={label} onPress={() => { if (strong !== v) { setStrong(v); setPage(1); } }}
                                          accessibilityRole="radio" accessibilityState={{ selected: strong === v }} accessibilityLabel={hint}
                                          style={[s.key, s.rangeKey, i === 0 ? s.rangeFirst : s.rangeLast, strong === v && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                          <Text style={[s.keyText, strong === v && { color: pt.ink.selected }]}>{label}</Text>
                        </TouchableOpacity>
                      ))}
                    </View>
                  )}
                </View>
              )}
              {qfOk && !tabView && (
                <View style={s.filters} accessibilityRole="toolbar" accessibilityLabel="Filter by signal quality">
                  <TouchableOpacity onPress={() => { setComplete((v) => !v); setPage(1); }} accessibilityRole="button" accessibilityState={{ selected: complete }}
                                    accessibilityLabel="Only items received to their end (no partial pictures or messages)"
                                    style={[s.key, complete && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                    <Text style={[s.keyText, complete && { color: pt.ink.selected }]}>COMPLETE ONLY</Text>
                  </TouchableOpacity>
                  <TouchableOpacity onPress={() => { setNoLoss((v) => !v); setPage(1); }} accessibilityRole="button" accessibilityState={{ selected: noLoss }}
                                    accessibilityLabel="Hide items where capture was lost on our side"
                                    style={[s.key, noLoss && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                    <Text style={[s.keyText, noLoss && { color: pt.ink.selected }]}>NO LOSS ON OUR SIDE</Text>
                  </TouchableOpacity>
                  {/* ★ compact on a phone: the signal keys as ONE joined segment (the time range's look) */}
                  <View style={[s.range, { marginBottom: 6, marginRight: 6 }]}>
                  {QUALITY_FILTERS.map((f, i) => (
                    <TouchableOpacity key={f.id || 'any'} onPress={() => { setQf(f.id); setPage(1); }} accessibilityRole="button"
                                      accessibilityState={{ selected: qf === f.id }} accessibilityLabel={f.title}
                                      style={[s.key, s.rangeKey, i === 0 && s.rangeFirst, i === QUALITY_FILTERS.length - 1 && s.rangeLast,
                                              qf === f.id && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                      <Text style={[s.keyText, qf === f.id && { color: pt.ink.selected }]}>{f.label}</Text>
                    </TouchableOpacity>
                  ))}
                  </View>
                  <TouchableOpacity onPress={() => setQHelp((v) => !v)} accessibilityRole="button" accessibilityState={{ expanded: qHelp }}
                                    accessibilityLabel="What the SNR colours and the warning sign mean" style={s.key}>
                    <Text style={s.keyText}>{qHelp ? 'HIDE HELP' : '?'}</Text>
                  </TouchableOpacity>
                </View>
              )}
              {qfOk && qHelp && !tabView && <Text style={[s.dim, { marginTop: 0, marginBottom: 6 }]}>{CAPTURE_HELP}</Text>}
              {pskTab ? <GalleryPskrTab pt={pt} getJson={getJson} active={tabActive} />
               : amTab ? (
                <GalleryAmateurTab pt={pt} getJson={getJson} getText={getText} range={galleryRangeQuery(rangeOk ? range : 'all')} rangeWords={rangeOk ? galleryRangePhrase(range) : ''}
                                   find={findOk ? find : ''} active={tabActive} onOpen={openAmRow}
                                   mapRow={digiC && onDigiMap ? (
                                     <TouchableOpacity onPress={() => onDigiMap('all')} accessibilityRole="button"
                                                       accessibilityLabel={`${digiC.title}. Show them on the digi modes map`} style={s.row}>
                                       <Text style={s.freq}>SPOTS</Text>
                                       <View style={{ flex: 1 }}>
                                         <Text style={s.name}>{digiC.title}</Text>
                                         <Text style={s.dim}>{digiC.src}</Text>
                                       </View>
                                       <View style={[s.key, s.mapKey]}><Text style={s.keyText}>MAP</Text></View>
                                     </TouchableOpacity>
                                   ) : null} />
              ) : items == null ? <ActivityIndicator style={{ marginTop: 24 }} /> : (
                <FlatList ref={listRef} data={items} keyExtractor={(it) => it.f} contentContainerStyle={scrollLane}
                  extraData={selOn ? sel : null}
                  ListFooterComponent={pages > 1 ? (
                    <View style={s.pager} accessibilityRole="toolbar">
                      <TouchableOpacity onPress={() => setPage(galleryClampPage(page - 1, pages))} disabled={page <= 1}
                                        style={[s.key, page <= 1 && s.off]} accessibilityRole="button" accessibilityLabel="Newer page">
                        <Text style={s.keyText}>{'\u2039 Newer'}</Text>
                      </TouchableOpacity>
                      {galleryPagerSlots(page, pages).map((sl, i) => sl === 'gap'
                        ? <Text key={`g${i}`} style={s.gap}>{'\u2026'}</Text>
                        : (
                          <TouchableOpacity key={sl} onPress={() => setPage(sl)} accessibilityRole="button" accessibilityLabel={`Page ${sl}`}
                                            accessibilityState={{ selected: sl === page }}
                                            style={[s.key, sl === page && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
                            <Text style={[s.keyText, sl === page && { color: pt.ink.selected }]}>{String(sl)}</Text>
                          </TouchableOpacity>
                        ))}
                      <TouchableOpacity onPress={() => setPage(galleryClampPage(page + 1, pages))} disabled={page >= pages}
                                        style={[s.key, page >= pages && s.off]} accessibilityRole="button" accessibilityLabel="Older page">
                        <Text style={s.keyText}>{'Older \u203a'}</Text>
                      </TouchableOpacity>
                      <Text style={s.pageLab}>{galleryPageLabel(page, pages)}</Text>
                    </View>
                  ) : null}
                  ListHeaderComponent={!loadErr && ((liveList && liveList.items.length > 0) || (navSum && navSum.stations.length > 0 && onNavtexMap) || (dscSum && onShipMap) || (digiC && onDigiMap) || skyRow) ? (<>
                  {/* ★★ b101 LIVE NOW — first: everything being received right now; WATCH opens it live */}
                  {!!liveList && liveList.items.length > 0 && (<>
                    <Text style={[s.tag, { color: '#FF6B6B', marginTop: 2 }]} accessibilityRole="header">
                      {`\u25CF ${liveHeading(liveList.items.length)}${liveWatchingLine(liveList) ? ` · ${liveWatchingLine(liveList)}` : ''}`}
                    </Text>
                    {liveList.items.map((lr) => (
                      <TouchableOpacity key={`live-${lr.via}-${lr.id}`} onPress={() => setLiveRow(lr)} accessibilityRole="button"
                                        accessibilityLabel={`Live: ${lr.title}, ${liveRowLine(lr)}. Watch it`}
                                        style={[s.row, { borderLeftWidth: 3, borderLeftColor: '#FF6B6B', paddingLeft: 6 }]}>
                        <Text style={[s.freq, { color: '#FF6B6B' }]}>LIVE</Text>
                        <View style={{ flex: 1 }}>
                          <Text style={s.name}>{lr.title}</Text>
                          <Text style={s.dim}>{liveRowLine(lr)}</Text>
                        </View>
                        <View style={[s.key, s.mapKey]}><Text style={s.keyText}>WATCH</Text></View>
                      </TouchableOpacity>
                    ))}
                  </>)}
                  {!!skyRow && (
                    <TouchableOpacity onPress={() => setSkyOpen(true)} accessibilityRole="button"
                                      accessibilityLabel={`Sky plot: ${skyRow}. Open it`} style={s.row}>
                      <Text style={s.freq}>SKY PLOT</Text>
                      <View style={{ flex: 1 }}>
                        <Text style={s.name}>{skyRow}</Text>
                        <Text style={s.dim}>Where this server's aerials hear the satellites, by SNR — grey where tracked but nothing decoded</Text>
                      </View>
                      <View style={[s.key, s.mapKey]}><Text style={s.keyText}>VIEW</Text></View>
                    </TouchableOpacity>
                  )}
                  {!!digiC && !!onDigiMap && (
                    <TouchableOpacity onPress={() => onDigiMap('all')} accessibilityRole="button"
                                      accessibilityLabel={`${digiC.title}. Show them on the digi modes map`} style={s.row}>
                      <Text style={s.freq}>SPOTS</Text>
                      <View style={{ flex: 1 }}>
                        <Text style={s.name}>{digiC.title}</Text>
                        <Text style={s.dim}>{digiC.src}</Text>
                      </View>
                      <View style={[s.key, s.mapKey]}><Text style={s.keyText}>MAP</Text></View>
                    </TouchableOpacity>
                  )}
                  {!!dscSum && !!onShipMap && (
                    <TouchableOpacity onPress={() => onShipMap('dsc', '')} accessibilityRole="button"
                                      accessibilityLabel={`${dscSum}. Show them on the aviation and maritime map`} style={s.row}>
                      <Text style={s.freq}>DSC</Text>
                      <View style={{ flex: 1 }}>
                        <Text style={s.name}>{dscSum}</Text>
                        <Text style={s.dim}>{DSC_GAL_WORDS}</Text>
                      </View>
                      <View style={[s.key, s.mapKey]}><Text style={s.keyText}>MAP</Text></View>
                    </TouchableOpacity>
                  )}
                  {!!navWords && !!onNavtexMap && (
                    <TouchableOpacity onPress={onNavtexMap} accessibilityRole="button"
                                      accessibilityLabel={`${navWords}. Show them on the aviation and maritime map`}
                                      style={s.row}>
                      <Text style={s.freq}>NAVTEX</Text>
                      <View style={{ flex: 1 }}>
                        {/* ★★ 12-14 the web's sentence (navtexMap.ts navGalSummary): sites, stations, messages, the furthest in NM */}
                        <Text style={s.name}>{navWords}</Text>
                        <Text style={s.dim}>{NAV_GAL_WORDS}</Text>
                      </View>
                      <View style={[s.key, s.mapKey]}><Text style={s.keyText}>MAP</Text></View>
                    </TouchableOpacity>
                  )}
                  </>) : null}
                  ListEmptyComponent={loadErr ? null : <Text style={s.dim}>{galleryViewEmpty(view, dxOk, findOk) || (galleryRangePhrase(rangeShown)
                    ? `Nothing ${kind ? 'from this decoder ' : ''}kept ${galleryRangePhrase(rangeShown)} — try a longer range.`
                    : kind ? 'Nothing from this decoder yet.' : 'Nothing decoded yet — background decoding fills this while nobody listens.')}</Text>}
                  renderItem={({ item: it }) => (
                    <TouchableOpacity onPress={() => { if (selOn) toggleSel(it.f); else void show(it); }} accessibilityRole="button"
                                      accessibilityState={selOn ? { selected: sel.has(it.f) } : undefined}
                                      style={[s.row, selOn && sel.has(it.f) && { backgroundColor: pt.ink.selectedBg }, (it.lv ?? 0) >= 2 && { borderLeftWidth: 3, borderLeftColor: (it.lv ?? 0) >= 3 ? '#FF4B4B' : '#FF8A3D', paddingLeft: 6 },
                                              // ★ beta88 a routine / safety DSC call with a position: its map pin's colour (DSC_PIN_COLOURS)
                                              it.k === 'dsc' && typeof it.plat === 'number' && (it.lv === 0 || it.lv === 1) && { borderLeftWidth: 3, borderLeftColor: it.lv === 1 ? '#E8C547' : '#9fb3c8', paddingLeft: 6 }]}>
                      {/* ★★★ b101 SELECT: a tick at the row's start (a press ticks instead of opening) */}
                      {selOn && <Text style={[s.tick, { color: sel.has(it.f) ? pt.ink.selected : pt.ink.textDim }]}>{sel.has(it.f) ? '\u2611' : '\u2610'}</Text>}
                      <Text style={s.freq}>{galleryFreq(it.hz)}</Text>
                      <View style={{ flex: 1 }}>
                        {/* ★★ b98 an hourly mesh log: its network's glyph and its hour in THIS phone's time */}
                        <View style={{ flexDirection: 'row', alignItems: 'flex-start' }}>
                          {isMeshLog(it) && !!modeIconFor(meshNetIconId(meshNetOf(it))) && (
                            <View style={{ marginTop: 2, marginRight: 5 }}><ModeIcon name={modeIconFor(meshNetIconId(meshNetOf(it)))!} size={14} color={pt.ink.text} /></View>
                          )}
                          <Text style={[s.name, { flexShrink: 1 }]}>{isMeshLog(it) ? meshLogTitle(it, Date.now() / 1000) : galleryTitleText(it.title, it.dx) || it.k.toUpperCase()/* ★★ 12-04 one distance: the badge's */}
                            <Text style={s.tag}>{`  ${galleryOriginTag(it)}`}</Text>
                            {/* ★★ 12-04 the distance once: the DX badge past the threshold (DX key on or off), else a plain chip */}
                            {(() => { const c = galleryDistChip(it.dx, dxKm); return c ? <Text style={s.tag}>{'  '}{c.dx ? <Text style={s.dxTag}>{` ${c.text} `}</Text> : c.text}</Text> : null; })()}
                            {/* ★★ beta98 (Stuart 11-28) the ORIGIN badge and the SNR chip side by side (THE chip's colours, the item's own scale), ⚠ when we lost capture */}
                            <CaptureChipInline q={captureOf(it)} />
                            {(!!it.partial || (isMeshLog(it) && meshIsLive(it, Date.now() / 1000))) && <Text style={s.tag}>{`${it.partial ? '  PARTIAL' : ''}${isMeshLog(it) && meshIsLive(it, Date.now() / 1000) ? '  · THIS HOUR' : ''}`}</Text>}
                          </Text>
                        </View>
                        {/* ★ only the parts an item has (an ISM day has no demodulator) — the web client's rule */}
                        <Text style={s.dim}>{[galleryWhen(it.t), (it.m || '').toUpperCase(), it.d, it.p, heardByText(it.ri, radios) || it.r, size(it.bytes),
                                              it.k === 'navtex' ? navtexSnrLine(snrOfItem(it)) : null].filter((x) => !!x).join(' · ')}</Text>
                        {/* ★★ beta96 a NAVTEX message's SNR timeline, thin (an older record: none) */}
                        {it.k === 'navtex' && <View style={{ marginTop: 3, maxWidth: 200 }}><SnrTimeline snr={snrOfItem(it)} height={3} /></View>}
                      </View>
                      {!!onShipMap && it.k === 'dsc' && typeof it.plat === 'number' && typeof it.plon === 'number' && (
                        <TouchableOpacity style={[s.key, s.mapKey]} accessibilityRole="button" accessibilityLabel={`Show this call's position on the aviation and maritime map: ${it.title}`}
                                          onPress={() => onShipMap('dsc', `d:g:${it.f}`)}>
                          <Text style={s.keyText}>MAP</Text>
                        </TouchableOpacity>
                      )}
                      {!!onShipMap && it.k === 'ais' && (
                        <TouchableOpacity style={[s.key, s.mapKey]} accessibilityRole="button" accessibilityLabel="Show the ships on the aviation and maritime map"
                                          onPress={() => onShipMap('ships', '')}>
                          <Text style={s.keyText}>MAP</Text>
                        </TouchableOpacity>
                      )}
                      {!!onDigiMap && DIGI_GAL_KINDS.includes(it.k) && (
                        <TouchableOpacity style={[s.key, s.mapKey]} accessibilityRole="button" accessibilityLabel={`Show the stations heard on the digi modes map: ${it.title}`}
                                          onPress={() => onDigiMap(digiGalItemWindow(it.t, Date.now() / 1000))}>
                          <Text style={s.keyText}>MAP</Text>
                        </TouchableOpacity>
                      )}
                      {!!onNodesMap && ismIsNodeCard(it) && (
                        <TouchableOpacity style={[s.key, s.mapKey]} accessibilityRole="button" accessibilityLabel={`Show the nodes heard on the map: ${it.title}`}
                                          onPress={() => { void nodesMap(it); }}>
                          <Text style={s.keyText}>MAP</Text>
                        </TouchableOpacity>
                      )}
                    </TouchableOpacity>
                  )} />
              )}
              {pskTab ? null : amTab ? <Text style={s.dim}>{AM_NOTE}</Text> : !!note && <Text style={s.dim}>{note}</Text>}
            </View>
        </SafeAreaView>
      </View>
    </Modal>
  );
}

function makeStyles(pt: PopupTokens) {
  return StyleSheet.create({
    scrim: { flex: 1, backgroundColor: 'rgba(0,0,0,0.6)', alignItems: 'center', justifyContent: 'center' },
    panel: { width: '94%', maxWidth: 640, height: '86%', backgroundColor: 'rgba(8,6,2,0.98)', borderRadius: 12,
             borderWidth: 1, borderColor: pt.ink.border, padding: 14 },
    head: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', marginBottom: 8 },
    title: { color: pt.ink.section, fontSize: 15, letterSpacing: 2, fontWeight: '600' },
    key: { borderWidth: 1, borderColor: pt.ink.keyBorder, borderRadius: 6, paddingHorizontal: 10, paddingVertical: 6, marginRight: 6, marginBottom: 6 },
    keyText: { color: pt.ink.key, fontSize: 13, letterSpacing: 1 },
    filters: { flexDirection: 'row', flexWrap: 'wrap', marginBottom: 6 },
    // ★ beta92 the time range: the maps' segmented keys (one joined row)
    range: { flexDirection: 'row', marginBottom: 6 },
    rangeKey: { borderRadius: 0, marginRight: 0, marginLeft: -1, marginBottom: 0, paddingHorizontal: 8 },
    rangeFirst: { borderTopLeftRadius: 6, borderBottomLeftRadius: 6, marginLeft: 0 },
    rangeLast: { borderTopRightRadius: 6, borderBottomRightRadius: 6 },
    row: { flexDirection: 'row', paddingVertical: 8, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: pt.ink.divider },
    freq: { color: pt.gold.readout, width: 92, fontVariant: ['tabular-nums'] },
    name: { color: pt.ink.text, fontSize: 14 },
    tag: { color: pt.ink.textFaint, fontSize: 10, letterSpacing: 1 },
    dim: { color: pt.ink.textDim, fontSize: 12, marginTop: 4 },
    meta: { color: pt.ink.textDim, fontSize: 12, marginBottom: 8 },
    trNote: { color: pt.ink.selected, fontSize: 11, letterSpacing: 1, marginBottom: 6 },
    textBox: { flex: 1, borderWidth: 1, borderColor: pt.ink.border, borderRadius: 8, padding: 10, backgroundColor: 'rgba(0,0,0,0.25)' },
    mono: { color: pt.ink.text, fontFamily: Platform.select({ ios: 'Menlo', default: 'monospace' }), fontSize: 13, lineHeight: 19 },
    image: { width: '100%', aspectRatio: 1.2, backgroundColor: '#fff' },
    imageBox: { width: '100%', position: 'relative' },
    pager: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', marginTop: 10 },
    gap: { color: pt.ink.textDim, marginRight: 6, marginBottom: 6 },
    pageLab: { color: pt.ink.textDim, fontSize: 12, marginLeft: 'auto', marginBottom: 6 },
    off: { opacity: 0.35 },
    mapKey: { alignSelf: 'center', marginLeft: 8, marginBottom: 0 },
    kindN: { color: pt.ink.textDim, fontSize: 11, letterSpacing: 0.5 },   // ★ 12-14 nothing under 11 pt   // ★★ b101 a kind key's count, small
    // ★★★ b101 the clean-up
    adminBar: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 8, paddingTop: 6, paddingBottom: 4, marginBottom: 8 },
    danger: { borderColor: 'rgba(255,90,90,0.65)' },
    dangerText: { color: '#FF8A80' },
    tick: { width: 22, fontSize: 16, alignSelf: 'center' },
    pwInput: { flex: 1, borderWidth: 1, borderRadius: 6, paddingHorizontal: 10, paddingVertical: 6, marginRight: 6, fontSize: 14 },
    // ★★ b101 the search box (a row of its own on a phone) and the DX badge — filled so it reads on every theme
    findInput: { flexBasis: 200, flexGrow: 1, minWidth: 160, marginBottom: 6 },
    dxTag: { color: '#1a1200', backgroundColor: '#ffb833', fontSize: 10, letterSpacing: 1, fontWeight: '700' },
  });
}
