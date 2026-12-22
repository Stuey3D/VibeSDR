/**
 * MapChrome — ★★★ beta97 THE MAP CONTROL CARDS IN THE APP (Stuart's design, signed off on the web 2026-11-27 —
 * docs/v12/MAP-CONTROL-CARDS.md, MAP-TEMPLATE.md rule 6). The map takes centre stage; everything else lives in CARDS
 * that pop out of small chips and shrink back. React Native over the map's WebView (a pad and the keyboard reach the
 * app through hardwareKeys → PanelNav, never the page), so every chip, key and row here walks with the D-pad.
 *
 *  ★ WHERE: src/utils/mapChrome.ts chromeGeom — from the WINDOW and the parent's measured insets, never the device. Tall:
 *    the red ✕ top-left, RATE top-right, the family down the left (MAP joins it when the stack fits), CHAT / HEALTH /
 *    TIME down the right, LIST bottom-left, ? + scale + [− +] bottom-right, the shared-tuner pill top-centre. Short
 *    landscape: ONE top row inside the safe rectangle (✕ first … RATE last), cards drop down, LIST a side panel, the
 *    pill at the bottom centre.
 *  ★ CARDS: TRANSIENT (TUNE, LAYERS, SERVERS, STATS, MAP, RATE, HELP, health / time in short landscape) — one at a time;
 *    fold on another card, a map tap, CARD_IDLE_MS untouched, × or BACK. LIST is the one STICKY card (remembered).
 *    Every card: a plain × top-right, a full border, opaque, no blur. Muted rim at rest; an open chip = a gold icon on a
 *    warm ground; bright green ONLY for the controller's focus (NavRing).
 *  ★ THE ASK LOCK: a refused ✕ / TUNE makes the pill and CHAT breathe (a radar pulse, ASK_PULSE_MS, then still) and the
 *    parent says why; TUNE's card fades while locked.
 *  ★ No dead controls (AGENTS.md): a card with nothing in it is not offered; RATE with one source is a reading.
 */
import { probeRender } from '../mapkit/mapProbe';
import React, { useContext, useEffect, useMemo, useRef, useState } from 'react';
import { AccessibilityInfo, Animated, Easing, Platform, ScrollView, StyleSheet, Text, TextInput, TouchableOpacity, View } from 'react-native';
import Slider from '@react-native-community/slider';
import AsyncStorage from '@react-native-async-storage/async-storage';
import Svg, { Path, Circle, SvgXml } from 'react-native-svg';
import type { LegendItem } from '../utils/mapLegend';
import { NavCtx, NavRow, NavRing, useNavButton, useNavFocus, useNavRange, usePanelNav, noteTouchInteraction } from './PanelNav';
import { DECODER_FONT } from './DecoderShell';
import { scrollLane } from '../constants/popupTokens';
import ModeIcon from './ModeIcon';
import { SnrChip } from './SnrChip';
import EdgeChip, { HealthTabIcon, ClockTabIcon } from './EdgeChip';
import MapMiniWaterfall, { type MwfFrame, type MwfStore } from './MapMiniWaterfall';
import { addKeyListener } from '../utils/hardwareKeys';
import { ListPager, pageBarItems, pageTotalWords, pageHeldWords, pageAriaWords, type PageEntry } from '../utils/listPages';   // ★★★ 11-30 the lists in pages of 100
import { CARD_IDLE_MS, MAP_HELP, MAP_HELP_NOTES, timeChipFor, timeChipWords, type TimeChip } from '../utils/mapCards';
import { chromeGeom, chromeGeomAt, cardBoxAt, cardRise, itemCardRoom, listShownNow, layerSplit, layerCountText, pillBox, chromeScale, liveBadges, rateChip, pillWords, ASK_PULSE_MS, GAP, CHIP, FTAB_H, LIST_CHIP_H, ROW_H,
         noticeHide, noticeHidden, type ChipId, type Insets, type GainRow, type RateRow } from '../utils/mapChrome';
import { TUNE_GROUP_LABEL, TUNE_ICON_PATH, AIR_SEA_ASK, tuneOffered, type AirSeaTuneRow } from '../services/airSeaTune';
import type { TrackRow } from '../services/tracks';
import { rowsCount, inOrder } from '../services/listSections';
import type { SnrMode } from '../utils/snrColour';
import type { MapWfModel } from '../utils/mapWfModel';
import type { ModeIconName } from '../utils/modeIcons';
import { ismMapIcon, type IsmDevice } from '../services/ism';
/** ★★ 12-15 the LAYERS chip's mesh glyphs: a MeshCore repeater / a Meshtastic node, as drawn on the map (16 pt) */
const meshXml = (kind: string) => ismMapIcon({ kind, ntype: 'repeater', seen: 0 } as unknown as IsmDevice).html
  .replace(/\swidth="[^"]*"/, ' width="16"').replace(/\sheight="[^"]*"/, ' height="16"').replace(/\sstyle="[^"]*"/, '');
const MESH_CHIP_XML: Record<'mesh' | 'meshtastic', string> = { mesh: meshXml('meshcore'), meshtastic: meshXml('meshtastic') };
import { SNAP_HELP, SNAP_WHAT, autoLatestLabel, autoFitLabel, type AutoChoice } from '../mapkit/mapSnap';   // ★★★ 12-15 AUTO follows the latest HFDL / DSC (SNAP)

/** ★ b101 a tab's figure only when there is something to count (the web's mapChrome setTabs: `t.n > 0`) — "SONDES" while
 *  searching, never "SONDES 0" or a floor-of-one "SONDES 1" with none heard. */
const tabKeyLabel = (t: { label: string; n?: number }) => (t.n ?? 0) > 0 ? `${t.label} ${t.n}` : t.label;
const tabKeyWords = (t: { label: string; n?: number }) => (t.n ?? 0) > 0 ? `${t.label}: ${t.n}` : t.label;


// ── the map's own dark chrome (the old bar's palette — not the faceplate's; MAP-CONTROL-CARDS "Skins") ──
const C = {
  ground: 'rgba(12,14,12,0.97)', rim: 'rgba(110,150,110,0.45)', ink: '#e8eef5', dim: '#9fb0c2', faint: '#6f8090',
  gold: '#ffd34d', warm: 'rgba(255,190,80,0.16)', red: '#e2483d', redGround: 'rgba(120,22,18,0.95)', live: '#5BE36B',
};
const F = DECODER_FONT;

export interface MapLayerRow { id: string; label: string; words: string; n?: number; colour?: string; live?: boolean; others?: string[]; group?: string;
  /** ★★★ beta97 the layer's count from this server's OTHER sources (both badges + both counts when this radio is live too) */
  nOther?: number;
  /** ★★★ beta97 hotfix how many of the layer's items have a position (the map draws only those): "0/25" when they differ */
  nPos?: number }
export interface MapStatsSection { mode: string; rows: Array<{ key: string; label: string; value: string; name: string }> }
export interface MapCtlState { auto: 'on' | 'off' | 'paused'; /** ★★★ 12-15 present = AUTO here FOLLOWS the latest HFDL / DSC (SNAP, mapSnap.ts) — its state; absent = the auto fit */ snap?: 'on' | 'off';
  /** ★★★ 12-21 with `snap`: who owns the camera (the two AUTO keys, one at a time) and what there is to follow */
  choice?: AutoChoice; snapKinds?: { hfdl: boolean; dsc: boolean }; rings?: boolean; range?: boolean; rangeOffered?: boolean; labels?: boolean; aircraft: boolean;
  /** ★★ 12-14 false = the receiver's place is unknown: RINGS greyed, with the reason (the web's mapChrome noRx) */
  rx?: boolean }
export interface MapGainHandlers { onAgc: (on: boolean) => void; onSet: (at: number) => void; onUnlock?: (password: string) => Promise<boolean>;
  /** ★★★ beta97 (Stuart, build 587: "gain controls bring up the main menu instead") the radio's OTHER controls — the hardware
   *  panel's own body (per radio.driver), drawn INLINE in the TUNE card under ⌄; never the radio's controls sheet over the map */
  extras?: React.ReactNode }

/** ★ The shared tuner's line + CHAT (dialChat.mapBarLine words — the SAME inputs as the controls bar's banner). */
export interface MapSharedProps {
  line: { show: boolean; text: string; dialLocked: boolean; why: string };
  chatDisabled: boolean;
  chatUnread: boolean;
  onChat: () => void;
}
/** ★ TUNE's mode list (airSeaTune.ts rows — THIS radio's vibeserver.json). */
export interface MapTuneProps {
  rows: AirSeaTuneRow[];
  chip: string;
  onPick: (id: string) => void;
  onRefused: (why: string) => void;
  /** ★★★ 12-09 AIR & SEA LIVE's entry: a new non-zero number opens TUNE by itself with AIR_SEA_ASK over the modes, once */
  ask?: number;
}
/** ★★★ What the SCREEN works out for the cards (SDRScreen — the web's asCardsSync): SERVERS, the gain row, STATS, RATE,
 *  HEALTH / TIME, the mini waterfall, SOURCES. Everything else comes from the map's own `trk`. */
export interface MapCardsIn {
  servers: MapChromeProps['servers'];
  gain: GainRow; gainH: MapGainHandlers;
  /** TUNE's line: the live mode's frequency, gain, capture */
  facts?: string;
  stats: MapChromeProps['stats'];
  rate: RateRow[];
  health: MapChromeProps['health'];
  time: MapChromeProps['time'];
  wf: MapChromeProps['wf'];
  sources?: Array<{ id: string; name: string; what: string; on: boolean }>;
  onSource?: (id: string, on: boolean) => void;
  /** LIST's facts: heard but not placed, sources hidden */
  listNote?: string;
  /** ★★★ 12-14 LAYERS' facts: the warnings in force (the web's warnWords) */
  layersNote?: string;
  /** ★★★ 12-14 MAP's: the furthest aircraft ("Furthest: RYR12K 213 NM SE") */
  far?: string;
}

export interface MapChromeProps {
  visible: boolean;
  winW: number; winH: number; insets: Insets;
  exit: { label: string; words: string; locked: boolean; onPress: () => void };
  /** SERVERS: LEAVE SERVER always works; then this server's other radios. */
  servers: { rows: Array<{ id: string; label: string; sub?: string }>; onPick: (id: string) => void;
             /** the card opened (and every 10 s while it stays open): the other radios' listeners are asked for (floored by the host) */
             onOpen?: () => void } | null;
  tune: { rows: AirSeaTuneRow[]; facts?: string; onPick: (id: string) => void; onRefused: (why: string) => void;
          gain: GainRow; gainH: MapGainHandlers; /** ★★★ 12-09 see MapTuneProps.ask */ ask?: number } | null;
  layers: { rows: MapLayerRow[]; toggled: Record<string, boolean>; onToggle: (id: string, on: boolean) => void;
            fam: Array<{ glyph: ModeIconName | 'mesh' | 'meshtastic'; n: number; colour: string; pos?: number; words?: string }>; note?: string } | null;
  stats: { sections: MapStatsSection[]; onPick: (key: string) => void } | null;
  map: { ctl: MapCtlState; onCtl: (k: 'auto' | 'snap' | 'fit' | 'rings' | 'range' | 'labels' | 'centre') => void;
         ranges?: Array<{ id: string; label: string; words: string }>; range?: string; onRange?: (id: string) => void;
         fitTo?: { groups: Array<{ id: string; label: string; n: number }>; pick: string; onPick: (id: string) => void };
         sources?: Array<{ id: string; name: string; what: string; on: boolean }>; onSource?: (id: string, on: boolean) => void;
         keyOn: boolean; onKey: (on: boolean) => void; extra?: React.ReactNode; far?: string;
         /** ★★★ beta97 the KEY's fold: the page's own legend, read (mapLegend.ts) — drawn HERE, never as the page's panel */
         keyItems?: LegendItem[]; onKeyCheck?: (i: number) => void;
         /** ★★★ beta97 the map's credits (attribution): the (i) in the bottom-right group shows / folds the page's own */
         credits?: { on: boolean; onToggle: () => void };
         /** ★★★ AUTO here FOLLOWS THE LATEST (the HFDL map's SNAP), not a fit — its label and words say so */
         autoFollow?: boolean;
         /** ★★★ the receiver's place unknown: SET MY LOCATION (a row here — no map draws its own button) */
         setLocation?: () => void };
  chat: { disabled: boolean; unread: boolean; onOpen: () => void } | null;
  rate: RateRow[];
  health: { colour: string; content: React.ReactNode } | null;
  time: { colour: string; frame: string; content: React.ReactNode } | null;
  shared: { text: string; dialLocked: boolean; why: string } | null;
  lockWhy: string; onLocked: (why: string) => void;
  list: ListIn;
  wf: { offered: boolean; model: MapWfModel | null; colormap: string; store: React.MutableRefObject<MwfStore>;
        sinkRef: React.MutableRefObject<((f: MwfFrame) => void) | null>; onShown: (on: boolean) => void } | null;
  scale: { mpp: number; nm: boolean } | null;
  onZoom: (dir: 1 | -1) => void;
  /** a tap on the map (the page told us): transient cards fold */
  mapTapSeq: number;
  /** ★★★ beta97 the map's notice (feedNotice: the feed lost, the time limit, the antenna) — a strip under the pill, × hides it
   *  until its words change; never the page's own banner */
  notice?: { title: string; text: string } | null;
  /** ★★★ beta97 the bottom-right group's top, from the window's foot (measured): the page opens its credits above it */
  onBrTop?: (px: number) => void;
  /** ★★★ beta97 hotfix the room a map item's own card may use (itemCardArea): the page places it there, never under a chip */
  onItemCardArea?: (a: { top: number; right: number; bottom: number; left: number }) => void;
  /** ★★★ 12-15 an item's own card is open on the map (the page's / the native map's — the track card, a spot or HFDL popup,
   *  an aircraft card); the host's STATION card (list.card) counts by itself. Where there is no room beside the LIST
   *  (itemCardRoom) the LIST folds to its chip while it is open and comes back when it shuts. */
  itemOpen?: boolean;
  /** ★★★ 12-15 shut that card (the folded LIST's chip pressed: the list comes back, the card gives way — one at a time) */
  onItemShut?: () => void;
  /** LIST's footprint for the page (the attribution, the fit's obstacle). */
  onFootprint?: (w: number, h: number, side: boolean) => void;
  /** the cards / maximised list cover the map: AUTO pauses (and resumes without a glide). */
  onCovered?: (covered: boolean) => void;
}
export interface ListIn {
  rows: TrackRow[];
  /** the ADS-B / NDB bodies' rows (AdsbLiveList / NdbLiveList), drawn first */
  extraRows?: React.ReactNode[];
  /** ★★★ 12-14 ONE LIST (the AIR & SEA map's AIRCRAFT with ADS-B live): the keys in the order to draw — the bodies' rows
   *  (their React keys, adsb:<hex>) and `rows` interleaved; anything not named follows in its own order */
  order?: string[];
  extraCount?: number;
  empty: string;
  status?: string;
  /** ★ words at the end of the list (its last page): why it stops — this device's ceiling ("4,096 of 5,210 …"), older on the server */
  more?: string;
  /* ★★★ 11-30 THE PAGES (src/utils/listPages.ts — Stuart: "100 the last line is the pages"): `rows` (and `extraRows`) are
   *  EVERY row; the drawer draws a page of 100 and the page bar as the list's last line. */
  /** what the rows are, for the bar's total: "422 aircraft" (default "items") */
  noun?: string;
  /** the true count, when it differs from the rows held (a server's total of messages) */
  total?: number;
  /** the list chip's number — the TRUE count (default: the total); never the rows drawn */
  count?: number;
  /** a new context (tab · sort · filter) is page 1, live (default tab + filter) */
  ctx?: string;
  /** more past the end (MESSAGES' older pages on the server): the last page asks for them (onBeyond — the host floors it) */
  beyond?: boolean;
  onBeyond?: () => void;
  fetching?: string;
  tabs?: Array<{ id: string; label: string; n: number }>; tab?: string; onTab?: (id: string) => void;
  sort?: string | null; onSort?: (s: string) => void;
  filter?: string; onFilterClear?: () => void;
  safety?: string[];
  /** ★★★ 12-14 the LIST's facts line (heard but not placed, sources hidden — the web's facts.list) */
  note?: string;
  selected?: string | null;
  onPick: (r: TrackRow) => void;
  /** under the rows: the data credit … */
  foot?: React.ReactNode;
  /** ★★ the mesh ROUTE key (the ISM maps): only while the chosen node carries a route — no dead control */
  route?: { name: string; on: boolean; heard?: boolean } | null;
  onRoute?: () => void;
  /** ★★★ b101 the list's own keys in its foot bar, beside the sort (the amateur map's LIVE · EXPAND · EXPLAIN — the web's
   *  MC.listKeys): only the keys that act here (no dead control) */
  keys?: Array<{ id: string; label: string; on?: boolean; words: string }>;
  onKey?: (id: string) => void;
  /** ★★★ b101 an item's own card drawn by the host (the amateur map's STATION card — the web's MC.itemCard): in the item
   *  card's room (itemCardArea); a phone shows one card at a time (a chip's card folds it away, and it folds theirs) */
  card?: { key: string; title: string; colour?: string; words: string; body: React.ReactNode; onClose: () => void } | null;
}

const LIST_OPEN_KEY = 'lsv_map_list_open', LIST_MAX_KEY = 'lsv_map_list_max';
/* ★★★ THE CHROME'S SIZE (Stuart, build 586 on the Mac: "super tiny"): every chip, card, key and line of text is drawn at the
 *  window's scale (mapChrome chromeScale — 1 on a phone, up to 1.45 on an iPad or a Mac window, as the rest of the app). */
const KCtx = React.createContext(1);
const SCALED_KEYS = new Set(['width', 'height', 'minWidth', 'minHeight', 'maxWidth', 'maxHeight', 'fontSize', 'lineHeight', 'letterSpacing', 'gap',
  'padding', 'paddingHorizontal', 'paddingVertical', 'paddingTop', 'paddingBottom', 'paddingLeft', 'paddingRight',
  'margin', 'marginHorizontal', 'marginVertical', 'marginTop', 'marginBottom', 'marginLeft', 'marginRight',
  'borderRadius', 'borderTopLeftRadius', 'borderTopRightRadius', 'borderBottomLeftRadius', 'borderBottomRightRadius', 'top', 'left', 'right', 'bottom']);
const styleCache = new Map<number, typeof RAW>();
function scaledStyles(k: number): typeof RAW {
  const kk = Math.round(k * 100) / 100;
  let out = styleCache.get(kk);
  if (!out) {
    const o: Record<string, Record<string, unknown>> = {};
    for (const [name, st] of Object.entries(RAW)) {
      const t: Record<string, unknown> = {};
      for (const [key, v] of Object.entries(st as Record<string, unknown>)) t[key] = typeof v === 'number' && SCALED_KEYS.has(key) ? v * kk : v;
      o[name] = t;
    }
    out = StyleSheet.create(o as never) as typeof RAW;
    if (styleCache.size > 8) styleCache.clear();
    styleCache.set(kk, out);
  }
  return out;
}
function useStyles() { return scaledStyles(useContext(KCtx)); }
function useK() { return useContext(KCtx); }
type Transient = ChipId | 'help' | null;

export default function MapChrome(p: MapChromeProps) {
  probeRender('MapChrome');   // ★ dev only (mapProbe)
  const [card, setCard] = useState<Transient>(null);
  /* ★★★ 12-09 (Stuart) AIR & SEA LIVE's FIRST OPENING asks: TUNE opens by itself with "Use this radio to decode?" over the
   *  modes — the radio is still where the listener left it. Once: the question goes when the card shuts, and later opens of
   *  TUNE are the plain list. The VIEWER never sends `ask` (its TUNE is there, closed, asking nothing); a map with no radio
   *  behind it has no TUNE at all. */
  const [asking, setAsking] = useState(0);
  const askSeen = useRef(0);
  const askNow = p.tune?.ask ?? 0;
  const askRows = !!p.tune && tuneOffered(p.tune.rows);
  const [, setNoticeX] = useState(0);   // ★★★ 12-09 re-render on × — what is hidden lives in noticeHidden (mapChrome.ts), for the session
  const [listOpen, setListOpen] = useState(p.winW >= 600);
  const [listMax, setListMax] = useState(false);
  const [pane, setPane] = useState<'list' | 'wf'>('list');
  const [healthOut, setHealthOut] = useState(false);
  const [timeOut, setTimeOut] = useState(false);
  const [pulseAt, setPulseAt] = useState(0);
  const [reduce, setReduce] = useState(false);
  useEffect(() => { AccessibilityInfo.isReduceMotionEnabled().then(setReduce).catch(() => {}); }, []);
  useEffect(() => {
    AsyncStorage.multiGet([LIST_OPEN_KEY, LIST_MAX_KEY]).then((kv) => {
      const o = kv[0][1], m = kv[1][1];
      if (o === '1' || o === '0') setListOpen(o === '1');
      if (m === '1') setListMax(true);
    }).catch(() => {});
  }, []);
  const keep = (k: string, v: boolean) => AsyncStorage.setItem(k, v ? '1' : '0').catch(() => {});

  // ── the offered chips (MAP-TEMPLATE rule 7) ──
  const rc = rateChip(p.rate);
  const chips: ChipId[] = [
    ...(p.servers ? ['servers' as const] : []), ...(p.tune ? ['tune' as const] : []), ...(p.layers && p.layers.rows.length ? ['layers' as const] : []),
    ...(p.stats && p.stats.sections.length ? ['stats' as const] : []), 'map', ...(p.chat ? ['chat' as const] : []),
    ...(p.health ? ['health' as const] : []), ...(p.time ? ['time' as const] : []), ...(rc.show ? ['rate' as const] : []),
  ];
  // ★★★ beta97 hotfix each family's count as drawn: "0/25" (on the map / heard) when they differ — the chip sizes itself to it
  const famCount = (f: { n: number; pos?: number }) => (f.n > 999 ? '999+' : layerCountText(f.n, f.pos));
  const famText = p.layers?.fam.map(famCount) ?? [];
  // ★★★ b100 the MAP chip's TIME INDICATOR (Stuart 11-29): read-only, the window MAP's TIME row is set to; none without one
  const timeNow = timeChipFor(p.map.ranges, p.map.range);
  const k = chromeScale(p.winW, p.winH);
  const geo = chromeGeomAt({ w: p.winW, h: p.winH, insets: p.insets, chips,
                             layersW: 30 + famText.reduce((a, t) => a + 18 + t.length * 7, 0), layersCompactW: 30 + (famText[0]?.length ?? 1) * 7 + 18,
                             // ★ tall: each family an icon over its count, the chip as tall and as wide as they need
                             layersTallH: famText.length ? famText.length * 31 + 10 : 44, layersTallW: 16 + Math.max(15, ...famText.map((t) => t.length * 7.2)),
                             rateW: Math.min(150, 26 + rc.text.length * 6.6 + (rc.more ? 26 : 0)), mapTime: !!timeNow }, k);
  const g = geo.g;

  // ── transient cards: one at a time; idle / map tap / another card fold it ──
  const idleT = useRef<ReturnType<typeof setTimeout> | null>(null);
  const idleArm = () => { if (idleT.current) clearTimeout(idleT.current); idleT.current = setTimeout(() => setCard(null), CARD_IDLE_MS); };
  useEffect(() => { if (card) idleArm(); else if (idleT.current) clearTimeout(idleT.current); return () => { if (idleT.current) clearTimeout(idleT.current); }; }, [card]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { setCard(null); }, [p.mapTapSeq]);
  useEffect(() => { if (!p.visible) { setCard(null); } }, [p.visible]);
  const toggle = (id: Transient) => { noteTouchInteraction(); setCard((c) => (c === id ? null : id)); };
  // ★ SERVERS open: each other radio's listeners, live while the card is open (every 10 s)
  useEffect(() => {
    if (card !== 'servers' || !p.servers?.onOpen) return;
    p.servers.onOpen();
    const t = setInterval(() => p.servers?.onOpen?.(), 10_000);
    return () => clearInterval(t);
  }, [card]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { p.onCovered?.(!!card || listMax); }, [card, listMax]);   // eslint-disable-line react-hooks/exhaustive-deps
  const phone = p.winW < 600;
  /* ★★★ 12-15 THE ITEM CARD'S ROOM AND THE FOLD (mapChrome.ts itemCardRoom / listShownNow — Stuart, build 686): the card goes
   *  beside the open LIST (right of it, else above it); with no room for it there (a 4-inch phone) it takes the LIST's place
   *  and the LIST folds to its chip while it is open — as a control card folds it on a phone — and comes back when it shuts.
   *  Worked from the list as the listener LEFT it (listOpen), so the room never flips with the fold it causes. */
  const [brH, setBrH] = useState(0);
  const listHOpen = listMax ? g.list.maxH : Math.min(g.list.maxH, (g.list.rows * ROW_H + 34) * k);
  const brLift = (on: boolean) => (!g.short && on && g.list.w >= p.winW - 60 ? listHOpen + FTAB_H * k : 0);   // BottomRight's lift
  const brTopAt = (lift: number) => (brH > 0 ? g.br.bottom + lift + (lift ? GAP : 0) + brH + 6 : 0);
  const room = itemCardRoom(g, { winW: p.winW, winH: p.winH, insets: p.insets, k, listH: listHOpen, listW: g.list.w, listOpen,
                                 brTop: brTopAt(0), brTopOpen: brTopAt(brLift(true)) });
  const itemOpen = !!p.itemOpen || !!p.list.card;
  const itemFolds = itemOpen && room.fold;
  // ★ a phone shows one card: LIST steps aside while a transient card is open there — and while an item card needs its room
  const listShown = listShownNow({ listOpen, phone, short: g.short, chipCard: !!card, itemCard: itemOpen, roomFold: room.fold });

  // ★★★ b101 a host's item card opened on a phone folds the chip's card (one card at a time)
  const hostCardKey = p.list.card?.key ?? '';
  useEffect(() => { if (hostCardKey && phone) setCard(null); }, [hostCardKey]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★★ 12-09 the ask opens TUNE — declared AFTER the resets above: they run on MOUNT too (mapTapSeq's "a tap on the map
   *  shuts the card"), and effects run in order, so the ask declared first was shut in the very commit that opened it
   *  (Stuart, Mac app build 610: "AIR & SEA LIVE doesn't ask"). Waits for the map to be shown, so a hidden map never uses it up. */
  useEffect(() => {
    if (!askNow || askNow === askSeen.current || !askRows || !p.visible) return;
    askSeen.current = askNow;
    setAsking(askNow); setCard('tune');
  }, [askNow, askRows, p.visible]);
  useEffect(() => { if (card !== 'tune' && asking) setAsking(0); }, [card, asking]);
  const locked = !!p.lockWhy;
  const refuse = () => { setPulseAt(Date.now()); p.onLocked(p.lockWhy); };

  // ── the pad: chips → the open card → LIST → bottom-right; BACK folds a card, then un-maximises, then exits ──
  const nav = usePanelNav(p.visible, { flat: true, onBack: () => {
    if (card) { setCard(null); return true; }
    if (listMax) { setListMax(false); keep(LIST_MAX_KEY, false); return true; }
    return false;
  } });
  // ★ the jog / right stick zooms the map (tune only via TUNE)
  useEffect(() => {
    if (!p.visible) return;
    const sub = addKeyListener('down', (e) => {
      const k = String((e as { key?: string }).key ?? '');
      if (k === 'ZoomIn' || k === '+' || k === '=') { p.onZoom(1); return true; }
      if (k === 'ZoomOut' || k === '-') { p.onZoom(-1); return true; }
      return false;
    }, { priority: 5 });
    return () => sub.remove();
  }, [p.visible, p.onZoom]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── LIST's footprint for the page ──
  const listH = !listShown ? LIST_CHIP_H * k : listHOpen;
  useEffect(() => { p.onFootprint?.(listShown ? g.list.w : 120, listH, g.list.side); }, [listShown, g.list.w, listH, g.list.side]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★★ beta97 hotfix the item card's room, told to the page whenever the chrome moves (its keys: whole points) */
  const cardArea = room.area;
  const cardAreaKey = [cardArea.top, cardArea.right, cardArea.bottom, cardArea.left].map(Math.round).join(',');
  useEffect(() => { p.onItemCardArea?.(cardArea); }, [cardAreaKey]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { p.wf?.onShown(listShown && pane === 'wf' && !!p.wf?.offered); }, [listShown, pane, p.wf?.offered]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { if (!p.wf?.offered && pane === 'wf') setPane('list'); }, [p.wf?.offered]);   // eslint-disable-line react-hooks/exhaustive-deps

  const s = scaledStyles(k);
  const box = (id: ChipId) => g.boxes[id]!;
  const cardAt = (id: ChipId) => cardBoxAt(geo, id, p.winW, p.winH);
  const chipIcon = (id: ChipId, col: string): React.ReactNode => {
    switch (id) {
      case 'exit': return <Text style={[s.exitX, { color: '#fff' }]}>{'✕'}</Text>;
      case 'servers': return <ModeIcon name="servers" size={22 * k} color={col} />;
      case 'tune': return <ModeIcon name="radio" size={22 * k} color={col} />;
      case 'stats': return <ModeIcon name="stats" size={22 * k} color={col} />;
      /* ★ MAP: the folded map with the camera's state on it — AUTO on (magnifier + A), paused (the pause), off (no entry) */
      case 'map': return (
        <View style={timeNow ? (g.short ? s.mapTimeRow : s.mapTimeCol) : undefined}>
          <View>
            <ModeIcon name="map" size={22 * k} color={col} />
            {/* ★★ b100 (Stuart 11-29): OFF is the zoom lens with the red no-entry over it (the web's form), not the sign alone */}
            <View style={s.mapState}>{p.map.ctl.auto === 'on' || p.map.ctl.auto === 'paused'
              ? <ModeIcon name={p.map.ctl.auto === 'on' ? 'zoomAuto' : 'zoomPause'} size={12 * k} color={p.map.ctl.auto === 'paused' ? '#ffb833' : C.live} />
              : <View><ModeIcon name="zoomLens" size={12 * k} color="#9fb0c2" />
                  <View style={StyleSheet.absoluteFill}><ModeIcon name="noEntry" size={12 * k} color="#ff5a4d" /></View></View>}</View>
          </View>
          {/* ★★★ b100 under the glyph (beside it in the short row): a muted clock over the window, or the session mark */}
          {timeNow && <TimeMark t={timeNow} short={g.short} />}
        </View>);
      case 'chat': return <ChatGlyph col={col} />;
      default: return null;
    }
  };
  /* ★★★ b102 (Stuart 12-06, Android 15 edge-to-edge: the ✕ ran up under the status bar and RATE's words sat behind it)
   *  every piece is placed at its box, which is inside the safe rectangle — nothing drawn under a bar and padded in */
  const corner = (id: 'exit' | 'rate') => { const b = box(id); return { left: b.x, top: b.y, width: b.w, height: b.h }; };
  // ★ a piece's edge that no longer meets the glass (an inset between it and the bar) keeps its rim — a finished edge
  // ★★ b104 (GitHub #77, Stuart 12-08) ANDROID: the system bars are see-through (edge-to-edge), so the map ran under the
  //   clock and the nav keys, and the ✕ / RATE pieces — square-topped, made to hang from a solid edge — hung from nothing.
  //   A bar in the pieces' own ground fills each inset, sized from the phone's OWN insets (3-button nav tall, gesture nav
  //   a sliver, none where there is no bar); the pieces meet it flush, so no rim on that edge. iOS keeps its glass.
  const barred = Platform.OS === 'android';
  const rimT = p.insets.top > 0 && !barred ? { borderTopWidth: 1 } : null;
  const rimL = p.insets.left > 0 && !barred ? { borderLeftWidth: 1 } : null;
  const rimR = p.insets.right > 0 && !barred ? { borderRightWidth: 1 } : null;
  /* ★★★ 12-09 (Stuart, the Mac window: with the title bar not drawn the ✕ and RATE hung from nothing) the two TOP corner
   *  pieces are rounded all round with their full rim, where they stand; the side chips keep hanging from their edge */
  const shapeOf = (side: 'T' | 'L' | 'R' | 'exit' | 'rate') => (g.short ? [s.tabShape, rimT]
    : side === 'exit' || side === 'rate' ? [s.cornerRound]
      : side === 'R' ? [s.edgeR, rimR] : side === 'L' ? [s.edgeL, rimL] : [s.tabShape, rimT]);
  const open = (id: Transient) => card === id;

  return (
    <KCtx.Provider value={k}>
    <NavCtx.Provider value={nav.navCtx}>
      <View style={StyleSheet.absoluteFill} pointerEvents="box-none" onTouchStart={() => { noteTouchInteraction(); if (card) idleArm(); }}>
        {barred && p.insets.top > 0 && <View pointerEvents="none" style={[s.sysBar, { left: 0, right: 0, top: 0, height: p.insets.top }]} />}
        {barred && p.insets.bottom > 0 && <View pointerEvents="none" style={[s.sysBar, { left: 0, right: 0, bottom: 0, height: p.insets.bottom }]} />}
        {barred && p.insets.left > 0 && <View pointerEvents="none" style={[s.sysBar, { left: 0, top: 0, bottom: 0, width: p.insets.left }]} />}
        {barred && p.insets.right > 0 && <View pointerEvents="none" style={[s.sysBar, { right: 0, top: 0, bottom: 0, width: p.insets.right }]} />}
        {/* ── the ✕ — the first tab / the top-left corner piece ── */}
        <NavRow>
          <ChipKey style={[s.exit, corner('exit'), ...shapeOf('exit'), p.exit.locked && s.dim]} words={p.exit.locked ? `${p.exit.words} — ${p.lockWhy}` : p.exit.words}
                   onPress={() => (p.exit.locked ? refuse() : p.exit.onPress())}>
            <Text style={s.exitX}>{'✕'}</Text>
          </ChipKey>
          {(['servers', 'tune', 'layers', 'stats', 'map', 'chat'] as ChipId[]).filter((id) => g.boxes[id] && g.cardFrom[id] !== 'R').map((id) => renderChip(id))}
          {(['chat', 'map'] as ChipId[]).filter((id) => g.boxes[id] && g.cardFrom[id] === 'R').map((id) => renderChip(id))}
          {g.short && p.health && renderShortEdge('health')}
          {g.short && p.time && renderShortEdge('time')}
          {rc.show && (
            <ChipKey style={[s.rate, corner('rate'), ...shapeOf('rate'), open('rate') && s.chipOpen]}
                     words={rc.more ? `${rc.text}, and ${rc.more} more sources — show each` : `Live: ${rc.text}`}
                     onPress={() => { if (rc.more) toggle('rate'); }}>
              <Text style={[s.rateTxt, open('rate') && { color: C.gold }]} numberOfLines={2}>{rc.text}{rc.more ? `  +${rc.more} ⌄` : ''}</Text>
            </ChipKey>
          )}
        </NavRow>

        {/* ── HEALTH + TIME, tall: the app's EdgeChip pair, map-styled (icon-only tabs, × on the card) ── */}
        {!g.short && p.health && g.boxes.health && (
          <EdgeChip onMap top={box('health').y} tucked={!healthOut} label="Server health" onTuck={() => setHealthOut(false)} onShow={() => setHealthOut(true)}
                    tabColour={p.health.colour} frameColour={C.rim} tabIcon={<HealthTabIcon colour={p.health.colour} />}>{p.health.content}</EdgeChip>
        )}
        {!g.short && p.time && g.boxes.time && (
          <EdgeChip onMap top={box('time').y} tucked={!timeOut} label="Time remaining" onTuck={() => setTimeOut(false)} onShow={() => setTimeOut(true)}
                    tabColour={p.time.colour} frameColour={p.time.frame} tabIcon={<ClockTabIcon colour={p.time.colour} />}>{p.time.content}</EdgeChip>
        )}

        {/* ── the shared-tuner pill ── */}
        {!!p.shared && <Pill g={g} winW={p.winW} winH={p.winH} text={p.shared.text} locked={p.shared.dialLocked} pulseAt={pulseAt} reduce={reduce}
                             onPress={() => p.chat?.onOpen()} disabled={!p.chat || p.chat.disabled} />}
        {/* ★★★ beta97 THE MAP'S NOTICE in the cards' layout (Stuart, build 587: the page's banner sat under the pill): a strip
            centred on the window just below the pill (tall) or above it (short), clear of the chip columns; × hides it until
            the words change */}
        {!!p.notice && !noticeHidden(p.notice.text) && (() => {
          const nw = Math.min(440 * k, p.winW - 2 * (CHIP + GAP) * k - p.insets.left - p.insets.right);
          const left = Math.max(p.insets.left + (CHIP + GAP) * k, p.winW / 2 - nw / 2);
          const v = g.pill.at === 'top' ? { top: (p.shared ? g.pill.y + g.pill.h : p.insets.top) + GAP * k } : { bottom: (p.shared ? p.winH - g.pill.y : p.insets.bottom) + GAP * k };
          return (
            <NavRow><View style={[s.notice, { left, width: nw }, v]} accessibilityRole="alert" accessibilityLabel={`${p.notice.title}: ${p.notice.text}`}>
              <View style={{ flex: 1, minWidth: 0 }}>
                <Text style={s.noticeHead}>{p.notice.title}</Text>
                <Text style={s.noticeTxt}>{p.notice.text}</Text>
              </View>
              <ChipKey style={s.cardX} words={`Hide the notice: ${p.notice.title}`} onPress={() => { noticeHide(p.notice!.text); setNoticeX((n) => n + 1); }} hitSlop={6}><Text style={s.cardXTxt}>{'\u00d7'}</Text></ChipKey>
            </View></NavRow>
          );
        })()}

        {/* ── the open transient card ── */}
        {card && card !== 'help' && renderCard(card as ChipId)}
        {card === 'help' && (
          <Card title="HELP" at={{ x: Math.max(8, p.winW - g.br.right - 330 * k), y: Math.max(g.safe.t + 8, 60 * k), w: Math.min(330 * k, p.winW - 16), maxH: p.winH - 140 * k }} onClose={() => setCard(null)}>
            {MAP_HELP.filter((h) => h.id === 'list' || h.id === 'map' || chips.includes(h.id as ChipId)).map((h) => (
              <Text key={h.id} style={s.helpLine}><Text style={s.helpName}>{h.name}  </Text>{h.words}</Text>
            ))}
            {MAP_HELP_NOTES.map((n, i) => <Text key={i} style={s.helpNote}>{n}</Text>)}
            {p.map.autoFollow && <Text style={s.helpNote}>{`${AUTO_FOLLOW_LABEL} (MAP): on this map the camera goes to the newest flight as it is heard, then after a few seconds back to the view it left; press it again to stop following.`}</Text>}
            {!!p.map.ctl.snap && !p.map.autoFollow && <Text style={s.helpNote}>{SNAP_HELP}</Text>}
          </Card>
        )}

        {/* ── LIST: the sticky drawer (or its chip) ── */}
        <ListDrawer g={g} p={p} shown={listShown} max={listMax} pane={pane} winW={p.winW} winH={p.winH}
                    onOpen={(v) => { setListOpen(v); keep(LIST_OPEN_KEY, v); if (v) setCard(null);
                                     // ★★★ 12-15 the LIST folded for an item card: its chip brings the list back and the card gives way
                                     if (v && itemFolds) { p.list.card?.onClose(); p.onItemShut?.(); } }}
                    onMax={(v) => { setListMax(v); keep(LIST_MAX_KEY, v); }} onPane={setPane} height={listH} />

        {/* ── ★★★ b101 the host's item card (the amateur map's STATION card): a phone shows it alone ── */}
        {!!p.list.card && !(phone && !!card) && <HostCard c={p.list.card} area={cardArea} winW={p.winW} winH={p.winH} />}

        {/* ── bottom-right: ? · scale · [− +] ── */}
        <BottomRight g={g} scale={p.scale} credits={p.map.credits} onTop={(px, h) => { setBrH(h); p.onBrTop?.(px); }} helpOpen={open('help')} onHelp={() => toggle('help')} onZoom={p.onZoom}
                     lift={brLift(listShown)} hide={listMax && !g.short && g.list.w >= p.winW - 60} />   {/* ★★★ beta97 (Stuart, build 587 on the Mac: the group was GONE with the list maximised) a maximised list beside the map leaves the map its zoom / ? / (i) — only a full-width one hides them */}
      </View>
    </NavCtx.Provider>
    </KCtx.Provider>
  );

  function renderChip(id: ChipId) {
    const b = box(id);
    const isOpen = open(id);
    const col = isOpen ? C.gold : C.ink;
    const pos = { left: b.x, top: b.y, width: b.w, height: b.h };   // ★★★ b102 inside the safe rectangle (corner())
    const shape = shapeOf(g.cardFrom[id] === 'R' ? 'R' : 'L');
    if (id === 'layers' && p.layers) {
      const fam = g.famCompact ? p.layers.fam.slice(0, 1) : p.layers.fam;
      return (
        <ChipKey key={id} style={[s.chip, shape, pos, isOpen && s.chipOpen]} words={`Layers: ${p.layers.fam.map((f) => f.words || (f.pos != null && f.pos !== f.n ? `${f.n}, ${f.pos} on the map` : `${f.n}`)).join('; ') || 'what is on the map'}`} onPress={() => toggle('layers')}>
          <View style={g.short ? s.famRow : s.famCol}>
            {fam.length ? fam.map((f, i) => (
              <View key={i} style={g.short ? s.famItemRow : s.famItem}>
                {f.glyph === 'mesh' || f.glyph === 'meshtastic'
                  /* ★★ 12-15 the mesh pair: the map's own marker in its own colours (the web's LAYER_GLYPH mesh / meshtastic) */
                  ? <SvgXml xml={MESH_CHIP_XML[f.glyph]} width={16 * k} height={16 * k} />
                  : <ModeIcon name={f.glyph} size={(g.short ? 15 : 15) * k} color={isOpen ? C.gold : f.colour} />}
                <Text style={[s.famN, isOpen && { color: C.gold }]} numberOfLines={1}>{famCount(f)}</Text>
              </View>
            )) : <ModeIcon name="aircraft" size={20 * k} color={col} />}
          </View>
        </ChipKey>
      );
    }
    if (id === 'chat' && p.chat) {
      return (
        <PulseWrap key={id} pulseAt={pulseAt} reduce={reduce} style={[s.chipPos, pos]}>
          <ChipKey style={[s.chip, shape, { width: '100%', height: '100%' }, p.chat.disabled && s.dim]} words={p.chat.disabled ? 'Chat is not available here' : `Chat${p.chat.unread ? ', unread' : ''}`}
                   onPress={() => { if (!p.chat!.disabled) p.chat!.onOpen(); }}>
            <ChatGlyph col={C.ink} />
            {p.chat.unread && <View style={s.badge} />}
          </ChipKey>
        </PulseWrap>
      );
    }
    const tuneLocked = id === 'tune' && locked;
    return (
      <ChipKey key={id} style={[s.chip, shape, pos, isOpen && s.chipOpen, tuneLocked && s.dim]}
               words={id === 'tune' && tuneLocked ? `Tune — ${p.lockWhy}` : `${CHIP_WORDS[id]}${id === 'map' && timeNow ? `. ${timeChipWords(timeNow)}` : ''}${isOpen ? ' — close' : ''}`}
               onPress={() => (tuneLocked ? refuse() : toggle(id))}>
        {chipIcon(id, col)}
      </ChipKey>
    );
  }
  function renderShortEdge(id: 'health' | 'time') {
    const b = g.boxes[id]; if (!b) return null;
    const v = id === 'health' ? p.health! : p.time!;
    return (
      <ChipKey key={id} style={[s.chip, ...shapeOf('T'), { left: b.x, top: b.y, width: b.w, height: b.h }, open(id) && s.chipOpen]}
               words={id === 'health' ? 'Server health' : 'Time remaining'} onPress={() => toggle(id)}>
        {id === 'health' ? <HealthTabIcon colour={v.colour} /> : <ClockTabIcon colour={v.colour} />}
      </ChipKey>
    );
  }
  function renderCard(id: ChipId) {
    const at = cardAt(id);
    const close = () => setCard(null);
    switch (id) {
      case 'servers': return p.servers && (
        <Card title="SERVERS" at={at} onClose={close}>
          {p.servers.rows.map((r) => <RowKey key={r.id} label={r.label} sub={r.sub} onPress={() => { close(); p.servers!.onPick(r.id); }} />)}
        </Card>);
      case 'tune': return p.tune && (
        <Card title="TUNE" at={at} onClose={close} faded={locked}>
          {!!asking && <Text style={s.ask} accessibilityRole="header">{AIR_SEA_ASK}</Text>}
          {!!p.tune.facts && <Text style={s.facts} numberOfLines={3}>{p.tune.facts}</Text>}
          <GainRowView row={p.tune.gain} h={p.tune.gainH} locked={locked} onLocked={refuse} />
          <TuneList t={p.tune} locked={locked} onLocked={refuse} onDone={close} />
        </Card>);
      case 'layers': return p.layers && (
        <Card title="LAYERS" at={at} onClose={close}>
          {!!p.layers.note && <Text style={s.facts}>{p.layers.note}</Text>}
          <LayerRows l={p.layers} />
        </Card>);
      case 'stats': return p.stats && <StatsCard at={at} st={p.stats} onClose={close} />;
      case 'map': return <MapCard at={at} m={p.map} onClose={close} />;
      case 'rate': return (
        <Card title="RATE" at={at} onClose={close}>
          {p.rate.map((r, i) => (
            <View key={i} style={s.rateRow} accessibilityLabel={`${r.name} ${r.rate}${r.mine ? ', this radio' : ''}${r.live ? '' : ', stalled'}`}>
              <View style={[s.dot, { backgroundColor: r.live ? C.live : '#7a6a50' }]} />
              <Text style={s.rateName} numberOfLines={1}>{r.name}{r.mine ? '  (this radio)' : ''}</Text>
              <Text style={s.rateVal}>{r.rate}</Text>
            </View>
          ))}
        </Card>);
      case 'health': return p.health && <Card title="SERVER HEALTH" at={at} onClose={close}>{p.health.content}</Card>;
      case 'time': return p.time && <Card title="TIME" at={at} onClose={close}>{p.time.content}</Card>;
      default: return null;
    }
  }
}

/** ★★★ b100 THE TIME INDICATOR on the MAP chip (mapCards.ts timeChipOf; the web's .tst): a muted clock, then the window in
 *  the chips' font, bright — or, for THIS SESSION (not a length of time), the session mark: a bar and a play triangle. */
function TimeMark({ t, short }: { t: TimeChip; short: boolean }) {
  const k = useContext(KCtx), s = scaledStyles(k);
  return (
    <View style={[s.timeMark, short && s.timeMarkShort]} accessibilityElementsHidden importantForAccessibility="no-hide-descendants">
      <ModeIcon name="clock" size={12 * k} color={C.dim} />
      {t.kind === 'session'
        ? <Svg width={12 * k} height={9 * k} viewBox="0 0 12 9"><Path d="M1.6 0.5h0.8a0.6 0.6 0 0 1 0.6 0.6v6.8a0.6 0.6 0 0 1-0.6 0.6h-0.8a0.6 0.6 0 0 1-0.6-0.6V1.1a0.6 0.6 0 0 1 0.6-0.6zM5 0.6v7.8L11.2 4.5z" fill={C.ink} /></Svg>
        : <Text style={s.timeTxt} numberOfLines={1}>{t.text}</Text>}
    </View>
  );
}
const CHIP_WORDS: Partial<Record<ChipId, string>> = { servers: 'Servers — leave, or switch radio', tune: 'Tune — mode and gain', layers: 'Layers',
  stats: 'Stats — newest, furthest, longest tracked', map: 'Map controls', chat: 'Chat' };

// ── pieces ──
function ChipKey({ style, words, onPress, children, hitSlop, padPress, preferred }: { style: unknown; words: string; onPress: () => void; children: React.ReactNode; hitSlop?: number;
                   /** what ENTER on a pad / keyboard does when it differs from a tap (the LIST stop: step into the rows) */
                   padPress?: () => void; preferred?: boolean }) {
  const { focused, viewRef } = useNavButton(padPress ?? onPress, false, { preferred: !!preferred });
  const { ring } = useNavFocus();
  return (
    <TouchableOpacity ref={viewRef as never} style={style as never} onPress={onPress} activeOpacity={0.75} accessibilityRole="button" accessibilityLabel={words}
                      hitSlop={hitSlop}>
      {children}
      <NavRing on={focused} color={ring} radius={10} />
    </TouchableOpacity>
  );
}
function ChatGlyph({ col }: { col: string }) {
  const k = useK();   // ★ the web's chat glyph: the bubble with its three dots
  return (
    <Svg width={22 * k} height={22 * k} viewBox="0 0 24 24">
      <Path d="M4 5.5h16v10H10l-4 3.5v-3.5H4z" fill="none" stroke={col} strokeWidth={1.9} strokeLinejoin="round" />
      <Circle cx={9} cy={10.5} r={1.1} fill={col} /><Circle cx={12} cy={10.5} r={1.1} fill={col} /><Circle cx={15} cy={10.5} r={1.1} fill={col} />
    </Svg>
  );
}
function PulseWrap({ pulseAt, reduce, style, children }: { pulseAt: number; reduce: boolean; style: unknown; children: React.ReactNode }) {
  const styles = useStyles();
  const a = useRef(new Animated.Value(0)).current;
  useEffect(() => {
    if (!pulseAt || reduce) return;
    a.setValue(0);
    const loop = Animated.loop(Animated.timing(a, { toValue: 1, duration: 850, easing: Easing.out(Easing.quad), useNativeDriver: true }));
    loop.start();
    const t = setTimeout(() => { loop.stop(); a.setValue(0); }, ASK_PULSE_MS);
    return () => { clearTimeout(t); loop.stop(); };
  }, [pulseAt, reduce]);   // eslint-disable-line react-hooks/exhaustive-deps
  return (
    <View style={style as never} pointerEvents="box-none">
      <Animated.View pointerEvents="none" style={[StyleSheet.absoluteFill, styles.pulseRing,
        { opacity: a.interpolate({ inputRange: [0, 1], outputRange: [0, 0.9] }).interpolate({ inputRange: [0, 0.9], outputRange: [0.9, 0] }),
          transform: [{ scale: a.interpolate({ inputRange: [0, 1], outputRange: [1, 1.35] }) }] }]} />
      {children}
    </View>
  );
}
function Pill({ g, winW, winH, text, locked, pulseAt, reduce, onPress, disabled }: { g: ReturnType<typeof chromeGeom>; winW: number; winH: number; text: string; locked: boolean; pulseAt: number; reduce: boolean; onPress: () => void; disabled: boolean }) {
  const styles = useStyles();
  const k = useK();
  // ★★★ centred on the window, ALWAYS: the room is the widest CENTRED box its band allows; the words fit that room
  const room = pillBox(g.pill, Infinity, winW).room;
  const words = pillWords(text, Math.floor((room - 24 * k) / (7.2 * k))   /* 11 pt mono ≈ 0.6 em + 0.5 spacing = 7.1 pt a character (6.4 let it ellipsise through the count) */);
  const box = pillBox(g.pill, Math.max(80 * k, (words.length * 7.2 + 26) * k), winW);
  const w = box.w;
  // ★★★ attached to its edge (the web's) — b102 the SAFE edge, below the bar / above the home bar (pad 0, kept for the geometry)
  const edgePad = g.pill.at === 'top' ? { paddingTop: g.pill.pad, ...(g.pill.y > 0 ? { borderTopWidth: 1 } : null) }
    : { paddingBottom: g.pill.pad, ...(g.pill.y + g.pill.h < winH - 0.5 ? { borderBottomWidth: 1 } : null) };
  return (
    <PulseWrap pulseAt={pulseAt} reduce={reduce} style={{ position: 'absolute', top: g.pill.y, left: box.left, width: w, height: g.pill.h }}>
      <NavRow>
        <ChipKey style={[styles.pill, locked && styles.pillLocked, g.pill.at === 'top' ? styles.pillTop : styles.pillBottom, edgePad, { width: '100%', height: '100%' }]}
                 words={`${text} — ${disabled ? 'chat is not available here' : 'open the chat'}`} onPress={() => { if (!disabled) onPress(); }}>
          <Text style={[styles.pillTxt, locked && { color: '#ff9d8a' }]} numberOfLines={1}>{words}</Text>
        </ChipKey>
      </NavRow>
    </PulseWrap>
  );
}
/** ★★ A card's own scroll, for what is inside it (the KEY fold scrolls itself into view when it opens). */
const CardScrollCtx = React.createContext<((y: () => number) => void) | null>(null);
function Card({ title, at, onClose, children, faded }: { title: string; at: { x: number; y: number; w: number; maxH: number; yMin?: number }; onClose: () => void; children: React.ReactNode; faded?: boolean }) {
  const styles = useStyles();
  const headH = StyleSheet.flatten(styles.cardHead).height as number;
  const [contentH, setContentH] = useState(0);
  const box = cardRise(at, contentH + headH);   // ★★ a long card rises beside its column rather than opening a short window
  const scrollTo = React.useCallback((y: () => number) => { setTimeout(() => (scope.scrollRef.current as any)?.scrollTo?.({ y: Math.max(0, y()), animated: true }), 120); }, []);   // y read when it runs: after the first layout   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★★ THE OPEN CARD IS THE PAD'S SCOPE (the web's rule): its keys walk, the highlighted one is scrolled into view (its own
   *  ScrollView carries the scope's scrollProps), and BACK — a pad's back, Escape or Backspace — shuts it; the chip that opened it
   *  is still the highlight in the chrome's own walk beneath. The × is a full 44-point target (Stuart, build 586: "can't close an
   *  open card"). */
  const scope = usePanelNav(true, { flat: true, onBack: () => { onClose(); return true; } });
  return (
    <NavCtx.Provider value={scope.navCtx}>
      <CardScrollCtx.Provider value={scrollTo}>
      <View style={[styles.card, { left: at.x, top: box.top, width: at.w, maxHeight: box.maxH }, faded && { opacity: 0.6 }]} accessibilityViewIsModal={false}>
        <View style={styles.cardHead}>
          <Text style={styles.cardTitle}>{title}</Text>
          <NavRow><ChipKey style={styles.cardX} words={`Close ${title.toLowerCase()}`} onPress={onClose} hitSlop={8}><Text style={styles.cardXTxt}>{'\u00d7'}</Text></ChipKey></NavRow>
        </View>
        <ScrollView {...scope.scrollProps} style={{ maxHeight: box.maxH - headH }}
                    contentContainerStyle={[scrollLane, { paddingBottom: 8 }]} keyboardShouldPersistTaps="handled">
          {/* ★★ the content's own height (its wrapper's layout — the scroller's content-size report lagged on the web build) */}
          <View onLayout={(e) => setContentH(e.nativeEvent.layout.height + 8 + 6)}>{children}</View>
        </ScrollView>
      </View>
      </CardScrollCtx.Provider>
    </NavCtx.Provider>
  );
}
function RowKey({ label, sub, onPress, on, right, dim }: { label: string; sub?: string; onPress: () => void; on?: boolean; right?: React.ReactNode; dim?: boolean }) {
  const styles = useStyles();
  return (
    <NavRow>
      <ChipKey style={[styles.rowKey, on && styles.rowKeyOn, dim && styles.dim]} words={`${label}${sub ? ', ' + sub : ''}`} onPress={onPress}>
        <View style={{ flex: 1, minWidth: 0 }}>
          <Text style={styles.rowKeyTxt} numberOfLines={1}>{label}</Text>
          {!!sub && <Text style={styles.rowKeySub} numberOfLines={1}>{sub}</Text>}
        </View>
        {right}
      </ChipKey>
    </NavRow>
  );
}
function Key({ label, on, onPress, words, dim }: { label: string; on?: boolean; onPress: () => void; words: string; dim?: boolean }) {
  const styles = useStyles();
  return (
    <ChipKey style={[styles.key, on && styles.keyOn, dim && styles.dim]} words={words} onPress={onPress}>
      <Text style={[styles.keyTxt, on && { color: '#111' }]} numberOfLines={1}>{label}</Text>
    </ChipKey>
  );
}

/** ★★★ THE ONE-ROW GAIN: [AGC name] value ⌄ (AGC on) · slider value [AGC name] (manual) · 🔒 + inline password (locked). */
function GainRowView({ row, h, locked, onLocked }: { row: GainRow; h: MapGainHandlers; locked: boolean; onLocked: () => void }) {
  const styles = useStyles();
  const [pw, setPw] = useState(false);
  const [pwText, setPwText] = useState('');
  const [pwMsg, setPwMsg] = useState('');
  const [drag, setDrag] = useState<number | null>(null);
  const [open, setOpen] = useState(false);
  if (row.kind === 'none' && !row.more) return null;
  const ask = () => { if (locked) { onLocked(); return true; } return false; };
  /* ★★★ ⌄ opens the radio's other controls IN PLACE (the hardware panel's body); none while the owner's lock holds (the
   *  inline unlock first), none where there are no extras (no dead control) */
  const canMore = row.more && !!h.extras && row.kind !== 'locked';
  const more = canMore ? <Key label={open ? '⌃' : '⌄'} on={open} words={open ? 'Hide the other radio controls' : 'More radio controls, here'} onPress={() => { if (!ask()) setOpen((v) => !v); }} /> : null;
  const extras = canMore && open ? <View style={styles.gainExtras}>{h.extras}</View> : null;
  if (row.kind === 'none') return <><NavRow><View style={styles.gainRow}><Text style={styles.gainLbl}>RADIO</Text><View style={{ flex: 1 }} />{more}</View></NavRow>{extras}</>;
  const agc = row.name ? <Key label={row.name} on={row.kind === 'auto'} words={`${row.name} — ${row.kind === 'auto' ? 'on; press for manual gain' : 'off; press to let it set the gain'}`}
                              onPress={() => { if (ask() || row.kind === 'locked') return; h.onAgc(row.kind !== 'auto'); }} /> : null;
  const val = drag != null ? row.value.replace(/[\d.]+/, String(drag)) : row.value;
  return (
    <>
      <NavRow>
        <View style={styles.gainRow} accessibilityRole="adjustable" accessibilityLabel={`Gain ${row.value}`}>
          {row.kind === 'manual' ? (
            <>
              {!!row.label && <Text style={styles.gainLbl}>{row.label}</Text>}
              <GainSlide row={row} onDrag={setDrag} onSet={(v) => { if (!ask()) h.onSet(v); }} />
              <Text style={styles.gainVal}>{drag != null ? '' : val}</Text>
              {agc}
            </>
          ) : (
            <>
              {agc}
              <Text style={[styles.gainVal, { flex: 1 }]}>{row.value}</Text>
              {row.kind === 'locked' && <Key label={'\u{1F512}'} words="Gain locked by the owner — enter the admin password" onPress={() => setPw((v) => !v)} />}
            </>
          )}
          {row.unlocked && <Text style={styles.gainLbl}>{'\u{1F513}'}</Text>}
          {more}
        </View>
      </NavRow>
      {pw && row.kind === 'locked' && (
        <NavRow>
          <View style={styles.gainRow}>
            <TextInput style={styles.pwIn} secureTextEntry autoComplete="current-password" placeholder="Admin password" placeholderTextColor={C.faint}
                       value={pwText} onChangeText={setPwText} onSubmitEditing={() => void unlock()} accessibilityLabel="Admin password" />
            <Key label="UNLOCK" words="Unlock with the admin password" onPress={() => void unlock()} />
            {!!pwMsg && <Text style={styles.gainLbl}>{pwMsg}</Text>}
          </View>
        </NavRow>
      )}
      {extras}
    </>
  );
  async function unlock() {
    if (!pwText || !h.onUnlock) return;
    setPwMsg('…');
    const ok = await h.onUnlock(pwText).catch(() => false);
    if (ok) { setPw(false); setPwText(''); setPwMsg(''); } else setPwMsg('Not accepted');
  }
}
/** The gain slider: a pad reaches it too (Enter, then left / right a step — useNavRange), the ring round it. */
function GainSlide({ row, onDrag, onSet }: { row: Extract<GainRow, { min: number }>; onDrag: (v: number | null) => void; onSet: (v: number) => void }) {
  const { focused, adjusting, viewRef } = useNavRange((dir) => onSet(Math.max(row.min, Math.min(row.max, row.at + dir * row.step))));
  const { ring } = useNavFocus();
  return (
    <View ref={viewRef as never} style={{ flex: 1 }}>
      <Slider style={{ flex: 1, height: 32 }} minimumValue={row.min} maximumValue={Math.max(row.min + row.step, row.max)} step={row.step} value={row.at}
              onValueChange={(v) => onDrag(Math.round(v))}
              onSlidingComplete={(v) => { onDrag(null); onSet(Math.round(v)); }}
              minimumTrackTintColor={C.gold} maximumTrackTintColor="#444" thumbTintColor={C.gold} accessibilityLabel={`Gain ${row.value}`} />
      <NavRing on={focused || adjusting} color={adjusting ? '#ffb833' : ring} radius={8} />
    </View>
  );
}
function TuneList({ t, locked, onLocked, onDone }: { t: NonNullable<MapChromeProps['tune']>; locked: boolean; onLocked: () => void; onDone: () => void }) {
  const styles = useStyles();
  if (!tuneOffered(t.rows)) return null;   // ★★★ 12-09 one row not yet live is a choice too (AIR & SEA LIVE asks)
  let last = '';
  return (
    <>
      {t.rows.map((r) => {
        const head = TUNE_GROUP_LABEL[r.group] !== last ? TUNE_GROUP_LABEL[r.group] : '';
        last = TUNE_GROUP_LABEL[r.group];
        return (
          <React.Fragment key={r.id}>
            {!!head && <Text style={styles.grp}>{head}</Text>}
            <RowKey label={r.name} sub={r.freq} on={r.live} dim={!!r.why}
                    right={<>{r.live && <Text style={styles.lv}>LIVE</Text>}<Svg width={16} height={16} viewBox="0 0 16 16"><Path d={TUNE_ICON_PATH[r.icon]} fill="#9fc6e6" /></Svg></>}
                    onPress={() => { if (locked) { onLocked(); return; } if (r.why) { t.onRefused(r.why); return; } onDone(); if (!r.live) t.onPick(r.id); }} />
          </React.Fragment>
        );
      })}
    </>
  );
}
function LayerRows({ l }: { l: NonNullable<MapChromeProps['layers']> }) {
  const styles = useStyles();
  const badges = liveBadges(l.rows);
  let lastG = '';
  return (
    <>
      {l.rows.map((r, i) => {
        const on = l.toggled[r.id] !== false;
        const head = r.group && r.group !== lastG ? r.group : '';
        if (r.group) lastG = r.group;
        const b = badges[i];
        const sp = layerSplit(r);   // ★★★ beta97 this radio AND others: both badges, both counts
        return (
          <React.Fragment key={r.id}>
            {!!head && <Text style={styles.grp}>{head}</Text>}
            <NavRow>
              <ChipKey style={[styles.rowKey, !on && styles.dim]} words={`${r.words}${sp.split ? `, ${sp.mine} from this radio, ${sp.other} from ${r.others!.join(', ')}` : `${r.n != null ? `, ${r.n}` : ''}${b ? `, ${b.words}` : ''}`}${r.n != null && r.nPos != null && r.nPos !== (sp.total ?? r.n) ? `, ${r.nPos} with position` : ''} — ${on ? 'shown; hide it' : 'hidden; show it'}`}
                       onPress={() => l.onToggle(r.id, !on)}>
                {!!r.colour && <View style={[styles.dot, { backgroundColor: r.colour }]} />}
                <Text style={[styles.rowKeyTxt, { flex: 1 }]} numberOfLines={1}>{r.label}</Text>
                {sp.split ? (
                  <>
                    <Text style={styles.lv}>LIVE</Text><Text style={[styles.layerN, styles.layerNMine]}>{sp.mine}</Text>
                    <Text style={[styles.lv, styles.lvOut]}>LIVE</Text><Text style={styles.layerN}>{sp.other}</Text>
                  </>
                ) : (
                  <>
                    {b && <Text style={[styles.lv, b.kind === 'other' && styles.lvOut]}>{b.text}</Text>}
                    {r.n != null && <Text style={styles.layerN}>{layerCountText(r.n, r.nPos)}</Text>}
                  </>
                )}
                <View style={[styles.toggle, on && styles.toggleOn]}><View style={[styles.toggleKnob, on && { alignSelf: 'flex-end' }]} /></View>
              </ChipKey>
            </NavRow>
          </React.Fragment>
        );
      })}
    </>
  );
}
function StatsCard({ at, st, onClose }: { at: { x: number; y: number; w: number; maxH: number }; st: NonNullable<MapChromeProps['stats']>; onClose: () => void }) {
  const styles = useStyles();
  const [mode, setMode] = useState('');
  const sec = st.sections.find((x) => x.mode === mode) ?? st.sections[0];
  return (
    <Card title="STATS" at={at} onClose={onClose}>
      {st.sections.length > 1 && (
        <NavRow><View style={styles.keyRow}>{st.sections.map((x) => <Key key={x.mode} label={x.mode} on={x.mode === sec?.mode} words={`${x.mode} stats`} onPress={() => setMode(x.mode)} />)}</View></NavRow>
      )}
      {sec?.rows.map((r) => <RowKey key={r.label} label={`${r.label}  ${r.value}`} sub={r.name} onPress={() => { onClose(); st.onPick(r.key); }} />)}
    </Card>
  );
}
function MapCard({ at, m, onClose }: { at: { x: number; y: number; w: number; maxH: number; yMin?: number }; m: MapChromeProps['map']; onClose: () => void }) {
  const styles = useStyles();
  const [fitOpen, setFitOpen] = useState(false);
  const c = m.ctl;
  return (
    <Card title="MAP" at={at} onClose={onClose}>
      {!!m.ranges?.length && (
        <NavRow><View style={styles.keyRow}>
          {m.ranges.map((x) => <Key key={x.id} label={x.label} on={m.range === x.id} words={x.words} onPress={() => m.onRange?.(x.id)} />)}
        </View></NavRow>
      )}
      <NavRow><View style={styles.keyRow}>
        {/* ★★★ 12-21 where HFDL / DSC positions are to follow (c.snap — Air & Sea, DSC): TWO keys, ONE owner (Stuart: "Auto – Fit
             to ADSB, Auto – Latest HFDL … only one at a time"); the lit one pressed = neither. The UberSDR HFDL map (autoFollow)
             keeps its one AUTO · follow latest. */}
        {c.snap && !m.autoFollow ? (() => {
          const fg = m.fitTo?.groups.find((x) => x.id === m.fitTo!.pick) ?? m.fitTo?.groups[0];
          const fitL = autoFitLabel(fg?.label), latL = autoLatestLabel(c.snapKinds ?? { hfdl: true, dsc: false });
          const fitOn = c.choice === 'fit' && c.auto === 'on', latOn = c.snap === 'on';
          return (<>
            <ChipKey style={[styles.key, fitOn && styles.keyOn, styles.keyWide]}
                     words={c.choice === 'fit' ? `${fitL} is ${c.auto === 'paused' ? 'paused while you move the map — press to carry on' : 'on — press to leave the camera be'}` : `${fitL}: press to keep it in view instead`}
                     onPress={() => m.onCtl('auto')}><AutoGlyph state={c.choice === 'fit' ? c.auto : 'off'} /><Text style={[styles.keyTxt, fitOn && { color: '#111' }]}>{fitL}</Text></ChipKey>
            <ChipKey style={[styles.key, latOn && styles.keyOn, styles.keyWide]}
                     words={latOn ? `${latL} is on — the camera goes to the newest ${SNAP_WHAT} as it is heard, then back; press to leave the camera be` : `${latL}: press to follow the newest ${SNAP_WHAT}`}
                     onPress={() => m.onCtl('snap')}><Text style={[styles.keyTxt, latOn && { color: '#111' }]}>{latL}</Text></ChipKey>
          </>);
        })() : (
        <ChipKey style={[styles.key, c.auto === 'on' && styles.keyOn, (m.autoFollow || !!c.snap) && styles.keyWide]} words={autoWords(c.auto, !!m.autoFollow || !!c.snap, c.snap ? SNAP_WHAT : 'flight')}
                 onPress={() => m.onCtl('auto')}><AutoGlyph state={c.auto} />{(m.autoFollow || !!c.snap) && <Text style={[styles.keyTxt, c.auto === 'on' && { color: '#111' }]}>{AUTO_FOLLOW_LABEL}</Text>}</ChipKey>
        )}
        <Key label="FIT" words={m.far ? `Frame it now. ${m.far}` : 'Frame it now'} onPress={() => m.onCtl('fit')} />
        {!!m.fitTo && m.fitTo.groups.length > 1 && <Key label="FIT TO ⌄" on={fitOpen} words="Choose which layer FIT frames" onPress={() => setFitOpen((v) => !v)} />}
        {c.aircraft && <Key label="RINGS" on={!!c.rings && c.rx !== false} dim={c.rx === false}
                            words={c.rx === false ? 'Not available: this server has not given its receiver position' : 'Range rings around the receiver'}
                            onPress={() => { if (c.rx !== false) m.onCtl('rings'); }} />}
        {c.aircraft && c.rangeOffered && <Key label="RANGE" on={!!c.range} words="ADS-B RANGE outline: the furthest aircraft heard on each bearing" onPress={() => m.onCtl('range')} />}
        {c.aircraft && <Key label="LABELS" on={c.labels !== false} words="Callsign and altitude beside each aircraft" onPress={() => m.onCtl('labels')} />}
        <Key label={'⌖'} words="Centre on the receiver" onPress={() => m.onCtl('centre')} />
      </View></NavRow>
      {fitOpen && m.fitTo && m.fitTo.groups.map((gq) => <RowKey key={gq.id} label={`${gq.label}  ${gq.n}`} on={m.fitTo!.pick === gq.id} onPress={() => { m.fitTo!.onPick(gq.id); setFitOpen(false); }} />)}
      {!!m.far && <Text style={styles.facts}>{m.far}</Text>}
      {m.extra}
      {!!m.sources?.length && (
        <>
          <Text style={styles.grp}>SOURCES</Text>
          {m.sources.map((x) => <RowKey key={`${x.id}:${x.name}`} label={x.name} sub={x.what} on={x.on} onPress={() => m.onSource?.(x.id, !x.on)} />)}
        </>
      )}
      {!!m.setLocation && <RowKey label="SET MY LOCATION" sub="Where this receiver is, so the distances mean something" onPress={() => { onClose(); m.setLocation?.(); }} />}
      <KeyRow on={m.keyOn} onPress={() => m.onKey(!m.keyOn)} />
      {m.keyOn && <KeyFold items={m.keyItems ?? []} onCheck={m.onKeyCheck} />}
    </Card>
  );
}
/** ★★ The KEY row: opened, its card scrolls so the row sits at the top with the fold below it (a short card — a Mac window,
 *  a landscape phone — would otherwise open it out of sight); once per opening, when its place is known. */
function KeyRow({ on, onPress }: { on: boolean; onPress: () => void }) {
  const scrollTo = useContext(CardScrollCtx);
  const y = useRef<number | null>(null), done = useRef(false);
  const go = () => { if (on && !done.current && y.current != null) { done.current = true; scrollTo?.(() => (y.current ?? 0) - 4); } };
  useEffect(() => { if (!on) done.current = false; else go(); }, [on]);   // eslint-disable-line react-hooks/exhaustive-deps
  return (
    <View onLayout={(e) => { y.current = e.nativeEvent.layout.y; go(); }}>
      <RowKey label={on ? 'KEY ⌃  (hide)' : 'KEY ⌄'} sub="What the colours and symbols mean" on={on} onPress={onPress} />
    </View>
  );
}
/** ★★★ beta97 THE KEY FOLD (the web's KEY fold in MAP CONTROLS): headings, swatch rows (a dot, a lettered mark, a glyph or the
 *  page's own SVG icon), the altitude bar and its axis, a switch row pressed back to the page. Inside the card's scroll. */
function KeyFold({ items, onCheck }: { items: LegendItem[]; onCheck?: (i: number) => void }) {
  const styles = useStyles();
  const k = useK();
  if (!items.length) return <Text style={styles.facts}>Reading the key…</Text>;
  return (
    <View style={styles.keyFold} accessibilityLabel="Key">
      {items.map((it, i) => {
        if (it.k === 'h') return <Text key={i} style={styles.grp}>{it.text}</Text>;
        if (it.k === 'bar') return <View key={i} style={styles.keyBar}>{it.stops.map((c, j) => <View key={j} style={{ flex: 1, backgroundColor: c }} />)}</View>;
        if (it.k === 'axis') return <View key={i} style={styles.keyAxis}>{it.labels.map((l, j) => <Text key={j} style={styles.keyAxisTxt}>{l}</Text>)}</View>;
        if (it.k === 'check') return <RowKey key={i} label={it.text} on={it.on} onPress={() => onCheck?.(it.i)} />;
        const sz = (it.size ?? 11) * k;
        return (
          <View key={i} style={styles.legRow} accessible accessibilityLabel={`${it.text}${it.n ? ', ' + it.n : ''}`}>
            <View style={styles.keySw}>
              {it.svg ? <KeyIcon xml={it.svg} size={18 * k} gc={it.gc} />
                : it.dot ? <View style={{ width: sz, height: sz, borderRadius: it.sq ? 3 * k : sz / 2, backgroundColor: it.dot, alignItems: 'center', justifyContent: 'center' }}>
                    {!!it.letter && <Text style={[styles.keyLetter, { color: it.ink ?? '#000' }]}>{it.letter}</Text>}</View>
                : it.glyph ? <Text style={[styles.keyGlyph, !!it.gc && { color: it.gc }]}>{it.glyph}</Text> : null}
            </View>
            <Text style={styles.legTxt}>{it.text}</Text>
            {!!it.n && <Text style={styles.keyN}>{it.n}</Text>}
          </View>
        );
      })}
    </View>
  );
}
/** ★★★ b101 (Mac Ha, 12-05): ONE KEY ICON CAN NEVER CLOSE THE MAP. The AIS ship's root CSS rotate made react-native-svg throw
 *  inside Svg's render — past SvgXml's own try — and the throw reached the map's PanelBoundary ("Map hit an error and was
 *  closed"). mapLegend.svgForRn now rewrites that SVG; this boundary is the floor under every other: an icon that throws, at
 *  parse (onError) or at render, draws a small dot in its colour (or nothing) and the rest of the KEY, and the map, carry on. */
/* SvgXml's own parse failure: it already draws `fallback`; a warning, never console.error (a red box in development) */
const keyIconParseError = (e: Error) => console.warn('KEY icon not parsed:', String(e?.message ?? e).split('\n')[0]);
class KeyIcon extends React.Component<{ xml: string; size: number; gc?: string }, { bad: boolean }> {
  state = { bad: false };
  static getDerivedStateFromError() { return { bad: true }; }
  componentDidCatch(e: unknown) { console.warn('KEY icon not drawn:', String((e as Error)?.message ?? e).split('\n')[0]); }
  componentDidUpdate(prev: { xml: string }) { if (prev.xml !== this.props.xml && this.state.bad) this.setState({ bad: false }); }
  render() {
    const { xml, size, gc } = this.props;
    const dot = gc ? <View style={{ width: size / 2, height: size / 2, borderRadius: size / 4, backgroundColor: gc }} /> : null;
    if (this.state.bad) return dot;
    return <SvgXml xml={xml} width={size} height={size} color={gc} onError={keyIconParseError} fallback={dot ?? undefined} />;
  }
}
/** ★★★ AUTO's words: a fit (frame everything shown) — or, on the HFDL map, FOLLOW LATEST (the camera goes to the newest flight). */
export const AUTO_FOLLOW_LABEL = 'AUTO \u00b7 follow latest';
export function autoWords(state: 'on' | 'off' | 'paused', follow: boolean, what = 'flight'): string {
  if (follow) return state === 'off' ? `${AUTO_FOLLOW_LABEL} is off \u2014 press to follow the newest ${what}` : `${AUTO_FOLLOW_LABEL} is on \u2014 the camera goes to the newest ${what} as it is heard, then back to the view it left; press to stop following`;
  return state === 'off' ? 'Auto fit is off \u2014 press to keep everything in view' : state === 'paused' ? 'Auto fit is paused \u2014 press to resume' : 'Auto fit is on \u2014 press to turn it off';
}
/** AUTO: the magnifier with an A; off = a red slash, paused = an amber pause. */
function AutoGlyph({ state }: { state: 'on' | 'off' | 'paused' }) {
  const col = state === 'on' ? '#111' : C.ink;
  return (
    <Svg width={22} height={18} viewBox="0 0 24 20">
      <Circle cx={9} cy={8} r={6} fill="none" stroke={col} strokeWidth={1.7} />
      <Path d="M13.5 12.5L18 17M6.5 11l2.5-6 2.5 6M7.4 9h3.2" fill="none" stroke={col} strokeWidth={1.5} strokeLinecap="round" />
      {state === 'off' && <Path d="M2 18L20 1" stroke="#ff5a4a" strokeWidth={2} strokeLinecap="round" />}
      {state === 'paused' && <Path d="M19 2v6M22 2v6" stroke="#ffb833" strokeWidth={2} strokeLinecap="round" />}
    </Svg>
  );
}

function BottomRight({ g, scale, credits, onTop, helpOpen, onHelp, onZoom, lift, hide }: { g: ReturnType<typeof chromeGeom>; scale: MapChromeProps['scale']; credits?: { on: boolean; onToggle: () => void }; onTop?: (px: number, h: number) => void; helpOpen: boolean; onHelp: () => void; onZoom: (d: 1 | -1) => void; lift: number; hide: boolean }) {
  const styles = useStyles();
  if (hide) return null;
  const bar = scaleBar(scale, 80);
  const pos = { right: g.br.right, bottom: g.br.bottom + lift + (lift ? GAP : 0) };
  return (
    <View style={[styles.br, pos, g.br.horizontal ? { flexDirection: 'row', alignItems: 'flex-end' } : { flexDirection: 'column', alignItems: 'flex-end' }]} pointerEvents="box-none"
          onLayout={(e) => onTop?.(Math.round(pos.bottom + e.nativeEvent.layout.height + 6), Math.round(e.nativeEvent.layout.height))}>
      {/* ★★ 12-14 THE CREDITS' (i) IS A SMALL MARK BESIDE THE SCALE, not a round key (Stuart: "unusually big for a tiny
          credits line toggle — it looks like an actual map control"; upright it also clipped the list's ⌃ tab). Still in this
          group (the attribution is a licence term), still a full finger's reach (hitSlop). */}
      <View style={styles.scaleRow} pointerEvents="box-none">
        {!!credits && <ChipKey style={styles.cred} hitSlop={12} words={credits.on ? 'Hide the map credits' : 'Show the map credits'} onPress={credits.onToggle}>
          <Text style={[styles.credTxt, credits.on && { color: C.gold }]}>i</Text>
        </ChipKey>}
        {bar && (
          <View style={styles.scale} accessibilityLabel={`Scale: ${bar.label}`}>
            <Text style={styles.scaleTxt}>{bar.label}</Text>
            <View style={[styles.scaleBar, { width: bar.px }]} />
          </View>
        )}
      </View>
      <NavRow>
        <View style={styles.zoomBox}>
          <ChipKey style={styles.zoomKey} words="Zoom out" onPress={() => onZoom(-1)}><Text style={styles.zoomTxt}>{'−'}</Text></ChipKey>
          <ChipKey style={styles.zoomKey} words="Zoom in" onPress={() => onZoom(1)}><Text style={styles.zoomTxt}>+</Text></ChipKey>
        </View>
        <ChipKey style={[styles.help, helpOpen && styles.chipOpen]} words="Help — what the chips and cards do" onPress={onHelp}>
          <Text style={[styles.helpTxt, helpOpen && { color: C.gold }]}>?</Text>
        </ChipKey>
      </NavRow>
    </View>
  );
}
/** A round-number scale bar ≤ maxPx: NM on the aviation map, else km. */
export function scaleBar(sc: { mpp: number; nm: boolean } | null, maxPx: number): { px: number; label: string } | null {
  if (!sc || !(sc.mpp > 0)) return null;
  const unit = sc.nm ? 1852 : 1000;
  const maxU = (sc.mpp * maxPx) / unit;
  const steps = [0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000];
  const v = [...steps].reverse().find((x) => x <= maxU) ?? steps[0];
  return { px: Math.max(8, Math.round((v * unit) / sc.mpp)), label: `${v} ${sc.nm ? 'NM' : 'km'}` };
}

// ── LIST: the sticky drawer ──
function ListDrawer({ g, p, shown, max, pane, winW, winH, onOpen, onMax, onPane, height }: {
  g: ReturnType<typeof chromeGeom>; p: MapChromeProps; shown: boolean; max: boolean; pane: 'list' | 'wf'; winW: number; winH: number;
  onOpen: (v: boolean) => void; onMax: (v: boolean) => void; onPane: (v: 'list' | 'wf') => void; height: number;
}) {
  const L = p.list;
  const extra = L.extraRows ?? [];
  const total = L.total ?? (extra.length + rowsCount(L.rows));   // ★★★ 12-14 section headings are not things
  const count = L.count ?? total;   // ★★★ 11-30 the chip says the TRUE count ("≡ 422"), never the rows drawn
  const wfOk = !!p.wf?.offered;
  /* ★★★ 11-30 THE PAGES: every row (the ADS-B / NDB bodies' first, then the rows) keyed; a page of 100 drawn; the order held
   *  off page 1 (listPages.ts). A page change redraws at once (pgTick); the pager's idle clock runs on the list's use. */
  const pagerRef = useRef<ListPager<PageItem>>(new ListPager<PageItem>()); const pager = pagerRef.current;
  const [pgTick, setPgTick] = useState(0);
  /* ★★★ 12-14 with `order` the bodies' rows and the rows are ONE sequence (interleaved); without it the bodies' come first */
  const seq = useMemo((): Array<{ key: string; item: PageItem }> => {
    const all = [...extra.map((n, i) => ({ key: String((n as React.ReactElement | null)?.key ?? `x:${i}`), item: { node: n } as PageItem })),
                 ...L.rows.map((r) => ({ key: r.key, item: { row: r } as PageItem }))];
    return inOrder(all, L.order);
  }, [extra, L.rows, L.order]);   // eslint-disable-line react-hooks/exhaustive-deps
  const allKeys = useMemo(() => seq.map((x) => x.key), [seq]);
  const itemOf = (i: number): PageItem => seq[i]?.item ?? {};
  pager.context(L.ctx ?? `${L.tab ?? ''}|${L.filter ?? ''}`);
  const pv = pager.view(allKeys, Date.now(), itemOf, !!L.beyond);
  void pgTick;
  const pageItems: Array<PageItem & { key: string; stale?: boolean }> = pv.entries.map((e: PageEntry<PageItem>) => ({ ...(e.stale ? e.last : itemOf(e.i)), key: e.key, stale: !!e.stale }));
  const pageKey = `${pv.page}`;
  // ★ the last page reached with more on the server: the host asks for the older page (it floors and de-duplicates)
  useEffect(() => { if (L.beyond && pv.page >= pv.pages) L.onBeyond?.(); });   // eslint-disable-line react-hooks/exhaustive-deps
  // ★ the scroll pause: scrolled away from the top, the rows hold still and "‖ +N" counts what came in; a tap resumes
  const [held, setHeld] = useState<Array<PageItem & { key: string; stale?: boolean }> | null>(null);
  const heldRef = useRef(held); heldRef.current = held;
  const rows = useMemo(() => {
    if (!held) return pageItems;
    const now = new Map(pageItems.map((x) => [x.key, x]));
    return held.map((h) => now.get(h.key) ?? { ...h, stale: true });   // ★ rows in place take their new content; gone ones dim
  }, [held, pageItems]);   // eslint-disable-line react-hooks/exhaustive-deps
  const newN = held ? pageItems.filter((r) => !held.some((h) => h.key === r.key)).length : 0;
  useEffect(() => { setHeld(null); }, [L.tab, L.filter, pageKey]);   // ★ b101 a new filter is a new list too; ★ 11-30 so is a page
  const pad = g.short ? 0 : 0;
  const k = useK();
  const styles = useStyles();
  /* ★★★ STUART'S LIST FLOW (as the R36S handheld): the LIST is ONE stop in the chrome's walk (Down from it goes past the rows
   *  to the bottom-right group). ENTER steps INTO it (the first row with a place on the map); Up / Down move row by row and the
   *  list SCROLLS to keep the row in view (this scope's scrollProps on the list's ScrollView — PanelNav revealIn). ENTER on a
   *  row selects it — centred on the map, its card opened — and the highlight moves INTO that card (ItemCard). BACK in the card
   *  shuts it and the highlight is on the SAME row; BACK again leaves the list (the highlight back on the LIST stop). */
  const [inside, setInside] = useState(false);
  const [item, setItem] = useState<TrackRow | null>(null);
  /* ★★★ beta97 (Stuart, build 587: "the enlarge button and the sort controls at the bottom need to be SEPARATE elements"):
   *  the drawer's own controls — the folder tabs (≋ swap, ⌃ maximise), the side panel's mode tabs, × ALL, ROUTE, and the foot
   *  bar (☰ hide, the mode tabs, ‖ +N, sort) — are their OWN stops in the chrome's walk, in visual order around the LIST
   *  stop: … → the top tabs → LIST (Enter in / Back out) → the bar's controls → the bottom-right group. Inside, they are the
   *  rows' scope's (Up from the first row reaches the top tabs, Down from the last the bar) — the rows only ever there. */
  const outerNav = useContext(NavCtx);
  useEffect(() => { if (!shown) { setInside(false); setItem(null); } }, [shown]);
  const scope = usePanelNav(inside, { flat: true, onBack: () => { setInside(false); setItem(null); return true; } });
  const scrollRef = scope.scrollRef;
  const firstPlaced = rows.find((r) => r.row && !r.row.noPos && !r.row.sec)?.key ?? rows.find((r) => !r.row?.sec)?.key;
  const firstRowAt = rows.findIndex((r) => !!r.row && !r.row.sec);
  /* ★★★ 11-30 a page change: the list back to its top; from a pad / keyboard the highlight lands on the new page's first row
   *  (that row takes it as it mounts — ListRow `take`). A row highlighted is where left / right page from. */
  const takeFirst = useRef(false);
  const rowFocus = useRef('');
  const pageGo = (to: number, fromKeys: boolean) => {
    const before = pager.page;
    pager.go(to, Date.now());
    if (pager.page === before) return false;
    setHeld(null);
    takeFirst.current = fromKeys && inside;
    scrollRef.current?.scrollTo({ y: 0, animated: false });
    setPgTick((t) => t + 1);
    return true;
  };
  const pageGoRef = useRef(pageGo); pageGoRef.current = pageGo;
  useEffect(() => {
    if (!shown || pane !== 'list') return;
    // ★ above the rows' own scope (PanelNav): PageUp / PageDown (a keyboard; a two-stick pad's L / R) anywhere in the open
    //   list, and left / right while a ROW is highlighted (rows are a column — left / right had nothing else to do there)
    const sub = addKeyListener('down', (e) => {
      if (e.key === 'PageUp' || e.key === 'PageDown') { pageGoRef.current(pagerRef.current.page + (e.key === 'PageDown' ? 1 : -1), true); return true; }
      if ((e.key === 'ArrowLeft' || e.key === 'ArrowRight') && rowFocus.current) return pageGoRef.current(pagerRef.current.page + (e.key === 'ArrowRight' ? 1 : -1), true);
      return false;
    }, { priority: 5 });
    return () => sub.remove();
  }, [shown, pane]);
  // ★ an item chosen on the map whose row is on another page: that page, its row lit (and in view, by the selection)
  const selWas = useRef<string | null | undefined>(undefined);
  useEffect(() => {
    const k = L.selected ?? null;
    if (k === selWas.current) return;
    selWas.current = k;
    if (k && !pv.entries.some((e) => e.key === k) && allKeys.includes(k)) { pager.reveal(k); setHeld(null); setPgTick((t) => t + 1); }
  });   // eslint-disable-line react-hooks/exhaustive-deps
  if (!shown) {
    // ★ the collapsed chip: one rounded rectangle [☰ n ⌃ | ≋]
    // ★★★ b102 tucked into the SAFE bottom-left corner (its rim hidden past the safe edges), never under the nav / home bar
    /* ★★ 12-14 BOTTOM-LEFT IN LANDSCAPE TOO (Stuart, iPhone on its side: the folded list "hovers at the top under the exit
     *  button awkwardly rather than the bottom left"). The side panel hangs from the top row when OPEN; folded, it is the
     *  same corner chip as upright — over the bottom inset, inside the left one. */
    const pos = g.list.side ? { left: g.list.x, bottom: g.list.bottom } : { left: g.list.x > 0 ? g.list.x : -2, bottom: (g.list.bottom > 0 ? g.list.bottom : -2) + pad };
    return (
      <NavRow>
        <View style={[styles.lChip, pos, !g.list.side && { paddingBottom: g.list.bottom > 0 ? 0 : 2, paddingLeft: g.list.x > 0 ? 0 : 2 }]}>
          <ChipKey style={styles.lChipKey} words={`Show the list, ${count}`} onPress={() => onOpen(true)}>
            <ModeIcon name="list" size={18 * k} color={C.ink} /><Text style={styles.lChipN}>{count}</Text><Text style={styles.lChipChev}>{'⌃'}</Text>
          </ChipKey>
          {wfOk && (
            <>
              <View style={styles.lChipSep} />
              <ChipKey style={styles.lChipKey} words="Open the live waterfall" onPress={() => { onPane('wf'); onOpen(true); }}>
                <ModeIcon name="waterfall" size={18 * k} color={C.ink} />
              </ChipKey>
            </>
          )}
        </View>
      </NavRow>
    );
  }
  const w = g.list.w;
  const sideTabs = g.list.side && pane === 'list' && (L.tabs?.length ?? 0) >= 2;
  /* ★★★ short landscape: the LIST is the LEFT SIDE PANEL, the full height under the top row (the web's) — never a short drawer */
  const pos = g.list.side ? { left: g.list.x, top: g.list.top, height: g.list.maxH }
    : { left: g.list.x, bottom: g.list.bottom, height };   // ★★★ b102 above the bottom inset, inside the side insets
  const bodyH = (pos.height as number) - 34 * k - (sideTabs ? 38 * k : 0);
  const pickRow = (r: TrackRow) => { L.onPick(r); };
  /* ★ the LIST stop (the chrome's walk): ENTER steps into the rows — a tap on it is nothing more than a tap on the drawer */
  const listStop = !inside ? <NavRow><ListStop words={`The list, ${count} — Enter to step into the rows`} onEnter={() => setInside(true)} /></NavRow> : null;
  const enterRow = (r: TrackRow) => { L.onPick(r); setItem(r); };
  return (
    <>
    <View style={[styles.drawer, { width: w }, pos, !g.list.side && styles.drawerFlush, !g.list.side && g.list.x > 0 && { borderLeftWidth: 1 }, !g.list.side && g.list.bottom > 0 && { borderBottomWidth: 1 }, inside && styles.drawerIn]} onTouchStart={noteTouchInteraction}>
      {/* ★ the LIST stop (the chrome's walk): ENTER steps into the rows — a tap on it is nothing more than a tap on the drawer */}
      <NavCtx.Provider value={inside ? scope.navCtx : outerNav}>
      {/* the folder tabs: swap (top-left), maximise (top-right) */}
      <NavRow>
        {wfOk && <ChipKey style={[styles.ftab, g.list.side ? { right: -34 * k, top: 0 } : { left: 8 * k, top: -FTAB_H * k }]} words={pane === 'wf' ? 'Show the list' : 'Show the live waterfall'}
                          onPress={() => onPane(pane === 'wf' ? 'list' : 'wf')}><ModeIcon name={pane === 'wf' ? 'list' : 'waterfall'} size={17 * k} color={C.ink} /></ChipKey>}
        {!g.list.side && <ChipKey style={[styles.ftab, { right: 8 * k, top: -FTAB_H * k }]} words={max ? 'Restore the list' : 'Maximise the list'} onPress={() => onMax(!max)}>
          <Text style={styles.ftabTxt}>{max ? '⌄' : '⌃'}</Text></ChipKey>}
      </NavRow>
      {/* ★★ the side panel's tabs: their own row at its head, wrapping — the foot bar is too narrow for them beside the keys */}
      {/* ★★ 12-14 ONE LINE, SCROLLED SIDEWAYS (Stuart, iPhone on its side: AIRCRAFT · MESSAGES · SHIPS · NAVTEX · NAVAIDS
          wrapped to a 2nd line over the list's first row — the row is 38 pt, the list below is sized to it) */}
      {sideTabs && <NavRow><ScrollView horizontal showsHorizontalScrollIndicator={false} style={styles.sideTabs} contentContainerStyle={styles.sideTabsIn}>
        {L.tabs!.map((t) => <Key key={t.id} label={tabKeyLabel(t)} on={L.tab === t.id} words={tabKeyWords(t)} onPress={() => L.onTab?.(t.id)} />)}
      </ScrollView></NavRow>}
      {pane === 'wf' && p.wf ? (
        <>{listStop}<View style={{ height: bodyH }}>
          <MapMiniWaterfall width={w - 2} height={bodyH} screenW={winW} screenH={winH} model={p.wf.model} colormap={p.wf.colormap} store={p.wf.store} sinkRef={p.wf.sinkRef} />
        </View></>
      ) : (
        <>
          {!!L.filter && <NavRow><View style={styles.listBar}><Text style={styles.status} numberOfLines={1}>{L.filter}</Text>
            <Key label={'× ALL'} words="Show every message" onPress={() => L.onFilterClear?.()} /></View></NavRow>}
          {(L.safety ?? []).map((t, i) => <Text key={i} style={styles.safety} numberOfLines={1}>{t}</Text>)}
          {!!L.note && <Text style={styles.listNote} numberOfLines={2}>{L.note}</Text>}
          {!!L.route && <NavRow><View style={styles.listBar}>
            <Key label={`${L.route.on ? 'HIDE ' : ''}${L.route.heard ? 'HEARD BY' : 'ROUTE'}`} on={L.route.on}
              words={L.route.heard ? `${L.route.on ? 'Hide' : 'Show'} which relays heard ${L.route.name} first-hand` : `${L.route.on ? 'Hide' : 'Show'} the route ${L.route.name}'s message came by, hop by hop`} onPress={() => L.onRoute?.()} />
            <Text style={styles.status} numberOfLines={1}>{L.route.name}</Text></View></NavRow>}
          {listStop}
          <NavCtx.Provider value={inside ? scope.navCtx : null}>
          <ScrollView ref={scrollRef} style={{ height: bodyH - ((L.filter ? 30 : 0) + (L.route ? 30 : 0) + (L.safety?.length ?? 0) * 18 + (L.note ? 40 : 0)) * k }} contentContainerStyle={scrollLane} keyboardShouldPersistTaps="handled"
                      scrollEventThrottle={16}
                      onScroll={(e) => { scope.scrollProps.onScroll(e); const y = e.nativeEvent.contentOffset.y;
                                         pager.touch(Date.now());   // ★ 11-30 reading the page: the hold's idle clock starts again
                                         if (y > 6 && !heldRef.current) setHeld(pageItems); else if (y <= 2 && heldRef.current) setHeld(null); }}>
            {rows.map((r, i) => r.node ? <React.Fragment key={r.key}>{r.stale ? <View style={styles.dim}>{r.node}</View> : r.node}</React.Fragment>
              : r.row?.sec ? <SecLine key={r.key} r={r.row} />   /* ★★★ 12-14 a heading / a note: words, never a stop */
              : <NavRow key={r.key}><ListRow r={r.row!} sel={!!L.selected && L.selected === r.key} preferred={r.key === firstPlaced} stale={r.stale}
                                               take={i === firstRowAt && takeFirst.current ? (id) => { takeFirst.current = false; scope.setFocused(id); } : undefined}
                                               onFocusRow={(on) => { if (on) rowFocus.current = r.key; else if (rowFocus.current === r.key) rowFocus.current = ''; }}
                                               onPress={() => { pager.touch(Date.now()); pickRow(r.row!); }} onEnter={() => enterRow(r.row!)} /></NavRow>)}
            {pv.page > pv.pages && <Text style={styles.empty} numberOfLines={2}>{L.fetching || 'Fetching older ones from the server\u2026'}</Text>}
            {!total && <Text style={styles.empty} numberOfLines={4}>{L.empty}</Text>}
            {!!total && !!L.more && pv.page >= pv.pages && <Text style={styles.empty} numberOfLines={3}>{L.more}</Text>}
            {(pv.pages > 1 || pv.page > 1 || !!L.beyond) && !!total && (
              /* ★★★ 11-30 THE PAGE BAR — the list's last line: ◀ 1 2 … N ▶ · "422 aircraft" · "order held" */
              <NavRow><View style={styles.pgBar} accessibilityRole="toolbar"
                            accessibilityLabel={pageAriaWords({ page: pv.page, pages: pv.pages, from: pv.from, to: pv.to, total }, L.noun ?? 'items')}>
                <Key label={'\u25c0'} words="Previous page" dim={pv.page <= 1} onPress={() => { pageGo(pv.page - 1, false); }} />
                {pageBarItems(Math.min(pv.page, pv.pages), pv.pages).map((n, i) => n == null
                  ? <Text key={`g${i}`} style={styles.pgGap}>{'\u2026'}</Text>
                  : <Key key={`p${n}`} label={String(n)} on={n === pv.page} words={`Page ${n}`} onPress={() => { pageGo(n, false); }} />)}
                <Key label={'\u25b6'} words={L.beyond && pv.page >= pv.pages ? 'Next page \u2014 older ones from the server' : 'Next page'}
                     dim={pv.page >= pv.pages + (L.beyond ? 1 : 0)} onPress={() => { pageGo(pv.page + 1, false); }} />
                <Text style={styles.pgTot} numberOfLines={1}>{pageTotalWords(total, L.noun ?? 'items')}</Text>
                {!!pageHeldWords(pv) && <Text style={styles.pgHeld} numberOfLines={1}>{pageHeldWords(pv)}</Text>}
              </View></NavRow>
            )}
            {L.foot}
          </ScrollView>
          </NavCtx.Provider>
        </>
      )}
      {/* ── the foot bar: chip · tabs · ‖ +N · sort ── */}
      <NavRow>
        <View style={styles.foot}>
          <ChipKey style={styles.footChip} words={`Hide the list, ${count}`} onPress={() => onOpen(false)}>
            <ModeIcon name="list" size={16 * k} color={C.ink} /><Text style={styles.lChipN}>{count}</Text><Text style={styles.lChipChev}>{'⌄'}</Text>
          </ChipKey>
          <ScrollView horizontal showsHorizontalScrollIndicator={false} style={{ flex: 1 }} contentContainerStyle={{ alignItems: 'center', gap: 4 }} keyboardShouldPersistTaps="handled">
            {pane === 'list' && !g.list.side && (L.tabs?.length ?? 0) >= 2 && L.tabs!.map((t) => <Key key={t.id} label={tabKeyLabel(t)} on={L.tab === t.id} words={tabKeyWords(t)} onPress={() => L.onTab?.(t.id)} />)}
            {pane === 'wf' && !!p.wf?.model && <Text style={styles.status} numberOfLines={1}>{p.wf.model.info}</Text>}
          </ScrollView>
          {pane === 'list' && (L.keys ?? []).map((x) => <Key key={`k:${x.id}`} label={x.label} on={!!x.on} words={x.words} onPress={() => L.onKey?.(x.id)} />)}
          {pane === 'list' && !!held && <Key label={`‖ +${newN}`} words={`Paused while you scroll — ${newN} new. Press to resume`} onPress={() => { setHeld(null); scrollRef.current?.scrollTo({ y: 0, animated: true }); }} />}
          {pane === 'list' && !!L.sort && (
            <ChipKey style={styles.key} words={L.sort === 'nearest' ? 'Sorted nearest first — press for latest' : 'Sorted latest first — press for nearest'}
                     onPress={() => L.onSort?.(L.sort === 'nearest' ? 'latest' : 'nearest')}>
              <ModeIcon name={L.sort === 'nearest' ? 'nearest' : 'clock'} size={16 * k} color={C.ink} />
            </ChipKey>
          )}
        </View>
      </NavRow>
      </NavCtx.Provider>
    </View>
    {item && <ItemCard r={item} g={g} list={L} onClose={() => setItem(null)} onCentre={() => L.onPick(item)} />}
    </>
  );
}
/** The LIST's one stop in the chrome's walk: ENTER (a pad's enter, the keyboard's Enter) steps into the rows. Drawn over the
 *  drawer's header line; a touch passes through to whatever is under it. */
function ListStop({ words, onEnter }: { words: string; onEnter: () => void }) {
  const { focused, viewRef } = useNavButton(onEnter);
  const { ring } = useNavFocus();
  return (
    <View ref={viewRef as never} style={StyleSheet.absoluteFill} pointerEvents="none" accessible accessibilityRole="button" accessibilityLabel={words}>
      <NavRing on={focused} color={ring} radius={12} />
    </View>
  );
}
/** ★★★ THE ITEM'S CARD for the pad (Stuart's flow, step 4): the row ENTER selected — centred on the map, its page card open —
 *  with the controls the pad can reach (the page's card is HTML, out of the pad's reach): ROUTE where its node carries one,
 *  CENTRE, CLOSE. Its own scope: the highlight lands on its first control; BACK shuts it and the highlight is on the same row. */
function ItemCard({ r, g, list, onClose, onCentre }: { r: TrackRow; g: ReturnType<typeof chromeGeom>; list: ListIn; onClose: () => void; onCentre: () => void }) {
  const styles = useStyles();
  const k = useK();
  const scope = usePanelNav(true, { flat: true, onBack: () => { onClose(); return true; } });
  const route = list.route && list.selected === r.key ? list.route : null;
  const x = g.list.side ? g.list.x + g.list.w + GAP * k : GAP * k;
  const kv = [r.sp, r.range && r.range !== 'no position' ? r.range : '', r.gs ?? '', r.age ? `heard ${r.age}` : ''].filter(Boolean).join(' \u00b7 ');
  return (
    <NavCtx.Provider value={scope.navCtx}>
      <View style={[styles.card, styles.itemCard, { left: x, top: g.safe.t + 70 * k, width: Math.min(320 * k, g.safe.r - x - GAP * k) }]} accessibilityLabel={`${r.name} card`}>
        <View style={styles.cardHead}>
          <Text style={styles.cardTitle} numberOfLines={1}>{r.name}</Text>
          <NavRow><ChipKey style={styles.cardX} words={`Close the ${r.name} card`} onPress={onClose} hitSlop={8}><Text style={styles.cardXTxt}>{'\u00d7'}</Text></ChipKey></NavRow>
        </View>
        {!!r.second && <Text style={styles.facts} numberOfLines={3}>{r.second}</Text>}
        {!!kv && <Text style={styles.facts} numberOfLines={2}>{kv}</Text>}
        <NavRow><View style={styles.keyRow}>
          {route && <ChipKey style={[styles.key, route.on && styles.keyOn]} preferred words={`${route.on ? 'Hide' : 'Show'} the route ${route.name}'s message came by`} onPress={() => list.onRoute?.()}>
            <Text style={[styles.keyTxt, route.on && { color: '#111' }]}>{route.on ? 'HIDE ROUTE' : 'ROUTE'}</Text></ChipKey>}
          <ChipKey style={styles.key} preferred={!route} words={`Centre ${r.name} on the map`} onPress={onCentre}><Text style={styles.keyTxt}>CENTRE</Text></ChipKey>
          <ChipKey style={styles.key} words="Close the card — back to the list" onPress={onClose}><Text style={styles.keyTxt}>CLOSE</Text></ChipKey>
        </View></NavRow>
      </View>
    </NavCtx.Provider>
  );
}
/** ★★★ b101 THE HOST's ITEM CARD (the amateur map's STATION card — the web's MC.itemCard frame): its title in its colour,
 *  × to close (BACK too), the body scrolling in the item card's room. Its own pad scope; the highlight lands on its first key. */
function HostCard({ c, area, winW, winH }: { c: NonNullable<ListIn['card']>; area: { top: number; right: number; bottom: number; left: number }; winW: number; winH: number }) {
  const styles = useStyles();
  const k = useK();
  const scope = usePanelNav(true, { flat: true, onBack: () => { c.onClose(); return true; } });
  const w = Math.max(200 * k, Math.min(340 * k, winW - area.left - area.right));
  const maxH = Math.max(160 * k, winH - area.top - area.bottom);
  return (
    <NavCtx.Provider value={scope.navCtx}>
      <View style={[styles.card, styles.itemCard, { left: area.left, top: area.top, width: w, maxHeight: maxH }]} accessibilityLabel={c.words}>
        <View style={styles.cardHead}>
          {!!c.colour && <View style={[styles.sw, { backgroundColor: c.colour, marginRight: 6 }]} />}
          <Text style={[styles.cardTitle, { flex: 1 }]} numberOfLines={1}>{c.title}</Text>
          <NavRow><ChipKey style={styles.cardX} words={`Close the ${c.title} card`} onPress={c.onClose} hitSlop={8}><Text style={styles.cardXTxt}>{'\u00d7'}</Text></ChipKey></NavRow>
        </View>
        <ScrollView ref={scope.scrollRef} style={{ maxHeight: maxH - 44 * k }} contentContainerStyle={scrollLane} keyboardShouldPersistTaps="handled" scrollEventThrottle={16} onScroll={scope.scrollProps.onScroll}>
          {c.body}
        </ScrollView>
      </View>
    </NavCtx.Provider>
  );
}
/** ★★★ beta97 the LIST's SNR chip (Stuart, build 587: "the dB reading in the list is tiny") — the web's size: about the row's
 *  facts, bold, a padded pill, at the chrome's scale; never smaller than the subtitle (lsecond). */
export const LIST_SNR_PT = 11.5;
/** A row: [flag] CALLSIGN [MIL]/[EMERG] [FL | nm | kt] … SNR chip + age */
/** ★★★ 11-30 one line of a page: an item's row, or an ADS-B / NDB body's own node (drawn first) */
type PageItem = { row?: TrackRow; node?: React.ReactNode };
/** ★★★ 12-14 a SECTION HEADING ("WARNINGS", "SHIPS — HEARD NOW") or a NOTE (the VOR FIX, "N of M shown") in a mixed list —
 *  the web's `.sec` / `.trkEmpty` lines. Read by a screen reader as a heading; never a pad stop, never pressed. */
function SecLine({ r }: { r: TrackRow }) {
  const styles = useStyles();
  return r.sec === 'head'
    ? <Text style={styles.secHead} accessibilityRole="header" numberOfLines={2}>{r.name}</Text>
    : <Text style={styles.secNote} numberOfLines={3}>{r.name}</Text>;
}
function ListRow({ r, sel, onPress, onEnter, preferred, stale, take, onFocusRow }: { r: TrackRow; sel: boolean; onPress: () => void; onEnter?: () => void; preferred?: boolean;
  /** ★★★ 11-30 gone, held in its place on a page whose order is held: dimmed */
  stale?: boolean;
  /** ★★★ 11-30 the first row of a page reached by the pad / keyboard: it takes the highlight as it mounts */
  take?: (id: number) => void;
  /** ★★★ 11-30 highlighted or not — where left / right page from */
  onFocusRow?: (on: boolean) => void }) {
  const styles = useStyles();
  const k = useK();
  // ★ a tap selects and centres it (the page opens its card); ENTER on a pad / keyboard does that AND opens the pad's item card
  const { focused, viewRef, id } = useNavButton(onEnter ?? onPress, false, { preferred: !!preferred });
  const takeRef = useRef(take); takeRef.current = take;
  useEffect(() => { takeRef.current?.(id); }, [id]);   // eslint-disable-line react-hooks/exhaustive-deps
  const focRef = useRef(onFocusRow); focRef.current = onFocusRow;
  useEffect(() => { focRef.current?.(focused); return () => { if (focused) focRef.current?.(false); }; }, [focused]);
  const { ring } = useNavFocus();
  const kv = [r.sp, r.range && r.range !== 'no position' ? r.range : '', r.gs ?? ''].filter(Boolean);
  return (
    <TouchableOpacity ref={viewRef as never} style={[styles.lrow, sel && styles.lrowSel, r.em && styles.lrowEm, r.noPos && { opacity: 0.65 }, r.dx && styles.lrowDx, stale && { opacity: 0.4 }]} onPress={onPress} activeOpacity={0.7}
                      accessibilityRole="button" accessibilityLabel={`${r.name}${r.mil ? ', military' : ''}${r.em ? ', emergency' : ''}, ${r.second}${kv.length ? ', ' + kv.join(', ') : ''}${r.age ? ', ' + r.age : ''}`}>
      <View style={{ flex: 1, minWidth: 0 }}>
        <View style={styles.lrowTop}>
          <View style={[styles.sw, { backgroundColor: r.colour }]} />
          {!!r.flag && <Text style={styles.flag}>{r.flag}</Text>}
          <Text style={[styles.lname, r.em && { color: '#ffb0a0' }]} numberOfLines={1}>{r.name}</Text>
          {r.mil && <Text style={[styles.tag, styles.tagMil]}>MIL</Text>}
          {r.em && <Text style={[styles.tag, styles.tagEm]}>EMERG</Text>}
          {r.dx && <Text style={[styles.tag, { backgroundColor: C.gold, color: '#111' }]}>DX</Text>}
          {kv.length > 0 && <Text style={styles.kv} numberOfLines={1}>{kv.join(' | ')}</Text>}
        </View>
        <Text style={styles.lsecond} numberOfLines={1}>{r.second}</Text>
      </View>
      {r.snrMode ? <SnrChip mode={r.snrMode as SnrMode} db={r.snr} size={LIST_SNR_PT * k} /> : null}
      {!!r.age && <Text style={styles.age}>{r.age}</Text>}
      <NavRing on={focused} color={ring} radius={4} />
    </TouchableOpacity>
  );
}
const RAW = {
  dim: { opacity: 0.42 },
  chip: { position: 'absolute', backgroundColor: C.ground, borderWidth: 1, borderColor: C.rim, alignItems: 'center', justifyContent: 'center' },
  chipPos: { position: 'absolute' },
  chipOpen: { backgroundColor: 'rgba(60,44,14,0.97)' },
  edgeL: { borderLeftWidth: 0, borderTopRightRadius: 12, borderBottomRightRadius: 12 },
  edgeR: { borderRightWidth: 0, borderTopLeftRadius: 12, borderBottomLeftRadius: 12 },
  tabShape: { borderTopWidth: 0, borderBottomLeftRadius: 10, borderBottomRightRadius: 10 },
  cornerRound: { borderRadius: 14 },   // ★★★ 12-09 the ✕ and RATE, rounded all round
  exit: { position: 'absolute', backgroundColor: C.redGround, borderColor: C.red, borderWidth: 1, alignItems: 'center', justifyContent: 'center' },
  sysBar: { position: 'absolute', backgroundColor: C.ground },
  exitX: { color: '#fff', fontSize: 20, fontWeight: '700' },
  rate: { position: 'absolute', backgroundColor: C.ground, borderColor: C.rim, borderWidth: 1, alignItems: 'center', justifyContent: 'center', paddingHorizontal: 6 },
  rateTxt: { fontFamily: F, fontSize: 11, color: C.ink, textAlign: 'center' },
  famCol: { alignItems: 'center', gap: 3 },
  famRow: { flexDirection: 'row', alignItems: 'center', gap: 6 },
  famItem: { alignItems: 'center' },
  famItemRow: { flexDirection: 'row', alignItems: 'center', gap: 2 },
  famN: { fontFamily: F, fontSize: 11.5, color: C.ink },
  badge: { position: 'absolute', top: 6, right: 6, width: 8, height: 8, borderRadius: 4, backgroundColor: '#ff6b5a' },
  pulseRing: { borderRadius: 14, borderWidth: 2, borderColor: '#ffcf7a' },
  pill: { backgroundColor: C.ground, borderWidth: 1, borderColor: C.rim, alignItems: 'center', justifyContent: 'center', paddingHorizontal: 10 },
  pillTop: { borderRadius: 12 },   // ★★★ 12-09 the SHARED TUNER line rounded all round, with its full rim (Stuart)
  pillBottom: { borderBottomWidth: 0, borderBottomLeftRadius: 0, borderBottomRightRadius: 0, borderTopLeftRadius: 12, borderTopRightRadius: 12 },
  pillLocked: { borderColor: 'rgba(255,120,100,0.6)', backgroundColor: 'rgba(58,20,16,0.96)' },
  pillTxt: { fontFamily: F, fontSize: 11, letterSpacing: 0.5, color: '#ffcf7a' },
  card: { position: 'absolute', backgroundColor: C.ground, borderWidth: 1, borderColor: C.rim, borderRadius: 12, paddingHorizontal: 8, paddingTop: 4, zIndex: 40 },
  cardHead: { flexDirection: 'row', alignItems: 'center', height: 46 },
  cardTitle: { flex: 1, fontFamily: F, fontSize: 11, letterSpacing: 1.4, color: C.dim },
  cardX: { width: 44, height: 44, marginRight: -8, alignItems: 'center', justifyContent: 'center' },
  cardXTxt: { color: C.ink, fontSize: 22, lineHeight: 24 },
  facts: { fontFamily: F, fontSize: 10.5, color: C.dim, paddingHorizontal: 4, paddingVertical: 4 },
  ask: { fontFamily: F, fontSize: 14, fontWeight: '700', color: C.gold, paddingHorizontal: 4, paddingTop: 2, paddingBottom: 6 },   // ★★★ 12-09 AIR & SEA LIVE's question
  grp: { fontFamily: F, fontSize: 9.5, letterSpacing: 1.2, color: C.faint, paddingHorizontal: 6, paddingTop: 8, paddingBottom: 3 },
  rowKey: { flexDirection: 'row', alignItems: 'center', gap: 8, minHeight: 40, paddingHorizontal: 8, paddingVertical: 4, borderRadius: 8 },
  rowKeyOn: { backgroundColor: 'rgba(255,211,77,0.12)' },
  rowKeyTxt: { fontSize: 13, color: C.ink, fontWeight: '600' },
  rowKeySub: { fontFamily: F, fontSize: 10.5, color: C.dim },
  key: { minWidth: 34, height: 30, paddingHorizontal: 8, borderRadius: 7, borderWidth: 1, borderColor: C.rim, alignItems: 'center', justifyContent: 'center' },
  keyOn: { backgroundColor: C.gold, borderColor: C.gold },
  keyWide: { flexDirection: 'row', gap: 5, paddingHorizontal: 8 },
  keyTxt: { fontFamily: F, fontSize: 10.5, letterSpacing: 0.6, color: C.ink },
  keyRow: { flexDirection: 'row', flexWrap: 'wrap', gap: 5, paddingVertical: 4 },
  gainRow: { flexDirection: 'row', alignItems: 'center', gap: 6, minHeight: 40, paddingHorizontal: 4 },
  gainLbl: { fontFamily: F, fontSize: 10, color: C.dim },
  gainVal: { fontFamily: F, fontSize: 12, color: C.ink, minWidth: 54, textAlign: 'right' },
  pwIn: { flex: 1, height: 32, borderWidth: 1, borderColor: C.rim, borderRadius: 6, color: C.ink, paddingHorizontal: 8 },
  lv: { fontFamily: F, fontSize: 9, fontWeight: '800', letterSpacing: 1, color: '#08140b', backgroundColor: C.live, borderWidth: 1, borderColor: C.live, borderRadius: 3, paddingHorizontal: 4, overflow: 'hidden' },
  lvOut: { backgroundColor: 'transparent', color: '#8fd79a', borderColor: '#4f8f5a' },
  layerN: { fontFamily: F, fontSize: 11, color: C.dim, minWidth: 26, textAlign: 'right' },
  layerNMine: { color: C.live, marginRight: 6 },
  gainExtras: { borderTopWidth: 1, borderTopColor: C.rim, marginTop: 4, paddingTop: 4 },
  notice: { position: 'absolute', flexDirection: 'row', alignItems: 'flex-start', gap: 8, backgroundColor: C.ground, borderWidth: 1, borderColor: C.rim,
            borderLeftWidth: 3, borderLeftColor: '#ff6b5e', borderRadius: 10, paddingVertical: 6, paddingLeft: 10, paddingRight: 4, zIndex: 30 },
  noticeHead: { fontFamily: F, fontSize: 10.5, fontWeight: '800', letterSpacing: 0.8, color: '#ff6b5e' },
  noticeTxt: { fontSize: 12, color: C.ink, marginTop: 1 },
  toggle: { width: 30, height: 16, borderRadius: 8, backgroundColor: '#333', padding: 2 },
  toggleOn: { backgroundColor: '#3f8f52' },
  toggleKnob: { width: 12, height: 12, borderRadius: 6, backgroundColor: '#ddd' },
  dot: { width: 8, height: 8, borderRadius: 4 },
  rateRow: { flexDirection: 'row', alignItems: 'center', gap: 8, height: 32, paddingHorizontal: 6 },
  rateName: { flex: 1, fontSize: 12.5, color: C.ink },
  rateVal: { fontFamily: F, fontSize: 12, color: C.ink },
  helpLine: { fontSize: 12.5, color: C.ink, paddingHorizontal: 4, paddingVertical: 3, lineHeight: 17 },
  helpName: { fontFamily: F, fontSize: 10.5, letterSpacing: 1, color: C.gold },
  helpNote: { fontSize: 11.5, color: C.dim, paddingHorizontal: 4, paddingVertical: 3, lineHeight: 16 },
  br: { position: 'absolute', gap: 6 },
  scale: { alignItems: 'flex-end', marginRight: 2 },
  scaleTxt: { fontFamily: F, fontSize: 9.5, color: '#fff', textShadowColor: '#000', textShadowRadius: 2 },
  scaleBar: { height: 4, borderWidth: 1.5, borderTopWidth: 0, borderColor: '#fff' },
  zoomBox: { flexDirection: 'row', backgroundColor: C.ground, borderWidth: 1, borderColor: C.rim, borderRadius: 10, overflow: 'hidden' },
  zoomKey: { width: 38, height: 36, alignItems: 'center', justifyContent: 'center' },
  zoomTxt: { color: C.ink, fontSize: 20 },
  credTxt: { fontFamily: 'Georgia', fontStyle: 'italic', fontWeight: '700', fontSize: 11, color: C.ink, opacity: 0.85 },
  cred: { width: 18, height: 18, borderRadius: 9, backgroundColor: 'rgba(0,0,0,0.45)', borderWidth: StyleSheet.hairlineWidth, borderColor: C.rim, alignItems: 'center', justifyContent: 'center' },
  scaleRow: { flexDirection: 'row', alignItems: 'flex-end', gap: 8 },
  help: { width: 36, height: 36, borderRadius: 18, backgroundColor: C.ground, borderWidth: 1, borderColor: C.rim, alignItems: 'center', justifyContent: 'center', marginLeft: 6 },
  helpTxt: { color: C.ink, fontSize: 17, fontWeight: '700' },
  lChip: { position: 'absolute', flexDirection: 'row', alignItems: 'center', backgroundColor: C.ground, borderWidth: 1, borderColor: C.rim, borderRadius: 12, minHeight: LIST_CHIP_H },
  lChipKey: { flexDirection: 'row', alignItems: 'center', gap: 6, height: LIST_CHIP_H, paddingHorizontal: 12 },
  lChipSep: { width: 1, height: 22, backgroundColor: C.rim },
  lChipN: { fontFamily: F, fontSize: 12.5, color: C.ink },
  lChipChev: { fontFamily: F, fontSize: 12, color: C.dim },
  keyFold: { paddingHorizontal: 4, paddingBottom: 6 },
  legRow: { flexDirection: 'row', alignItems: 'center', minHeight: 24, gap: 8 },
  keySw: { width: 22, alignItems: 'center', justifyContent: 'center' },
  keyLetter: { fontFamily: F, fontSize: 9, fontWeight: '700' },
  keyGlyph: { fontSize: 14, color: C.ink },
  legTxt: { flex: 1, fontSize: 12.5, color: C.ink },
  keyN: { fontFamily: F, fontSize: 11, color: C.dim },
  keyBar: { flexDirection: 'row', height: 8, borderRadius: 4, overflow: 'hidden', marginTop: 6, marginHorizontal: 4 },
  keyAxis: { flexDirection: 'row', justifyContent: 'space-between', marginHorizontal: 4, marginTop: 2, marginBottom: 4 },
  keyAxisTxt: { fontFamily: F, fontSize: 9.5, color: C.dim },
  drawer: { position: 'absolute', backgroundColor: C.ground, borderWidth: 1, borderColor: C.rim, borderRadius: 12 },
  drawerFlush: { borderLeftWidth: 0, borderBottomWidth: 0, borderBottomLeftRadius: 0, borderTopLeftRadius: 0 },
  sideTabs: { flexGrow: 0, height: 38, borderBottomWidth: 1, borderBottomColor: C.rim },
  sideTabsIn: { flexDirection: 'row', alignItems: 'center', gap: 4, paddingHorizontal: 6 },
  drawerIn: { borderColor: '#ffd34d' },
  itemCard: { zIndex: 60, paddingBottom: 8 },
  mapState: { position: 'absolute', right: -7, bottom: -6, backgroundColor: 'rgba(12,14,12,0.95)', borderRadius: 7 },
  // ★★★ b100 the MAP chip's time indicator (TimeMark): under the glyph (tall), beside it (short row), a rim-coloured rule between
  mapTimeCol: { alignItems: 'center', gap: 9 },
  mapTimeRow: { flexDirection: 'row', alignItems: 'center', gap: 9 },
  timeMark: { alignItems: 'center', gap: 1, borderTopWidth: 1, borderTopColor: C.rim, paddingTop: 3, minWidth: 26 },
  timeMarkShort: { borderTopWidth: 0, paddingTop: 0, borderLeftWidth: 1, borderLeftColor: C.rim, paddingLeft: 5, minWidth: 0 },
  timeTxt: { fontFamily: F, fontSize: 10, fontWeight: '700', color: C.ink },
  ftab: { position: 'absolute', width: 34, height: FTAB_H, backgroundColor: C.ground, borderWidth: 1, borderBottomWidth: 0, borderColor: C.rim, borderTopLeftRadius: 8, borderTopRightRadius: 8, alignItems: 'center', justifyContent: 'center' },
  ftabTxt: { color: C.ink, fontSize: 13 },
  foot: { height: 34, flexDirection: 'row', alignItems: 'center', gap: 6, paddingHorizontal: 6, borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: C.rim },
  footChip: { flexDirection: 'row', alignItems: 'center', gap: 5, height: 30, paddingHorizontal: 6 },
  listBar: { flexDirection: 'row', alignItems: 'center', gap: 6, height: 30, paddingHorizontal: 8 },
  // ★★★ 11-30 the page bar — the list's last line
  pgBar: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 4, paddingHorizontal: 8, paddingVertical: 8, borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: C.rim },
  pgGap: { fontFamily: F, fontSize: 12, color: C.faint, paddingHorizontal: 2 },
  pgTot: { fontFamily: F, fontSize: 12, color: C.ink, marginLeft: 'auto' },
  pgHeld: { fontFamily: F, fontSize: 10.5, color: C.dim, width: '100%', textAlign: 'right' },
  status: { flex: 1, fontFamily: F, fontSize: 10.5, color: C.dim },
  safety: { height: 18, lineHeight: 18, paddingHorizontal: 10, fontFamily: F, fontSize: 10.5, backgroundColor: '#3a2a10', color: '#ffe2a8' },
  empty: { fontFamily: F, fontSize: 12, color: C.dim, padding: 10, lineHeight: 17 },
  listNote: { fontFamily: F, fontSize: 11, color: C.dim, paddingHorizontal: 10, paddingVertical: 3, lineHeight: 15, maxHeight: 40 },
  secHead: { fontFamily: F, fontSize: 11, letterSpacing: 1, fontWeight: '700', color: C.gold, paddingHorizontal: 10, paddingTop: 8, paddingBottom: 3 },
  secNote: { fontFamily: F, fontSize: 13, color: C.ink, paddingHorizontal: 10, paddingVertical: 5, lineHeight: 17 },
  lrow: { height: ROW_H, flexDirection: 'row', alignItems: 'center', gap: 6, paddingHorizontal: 8 },
  lrowSel: { backgroundColor: 'rgba(255,229,102,0.12)', borderLeftWidth: 2, borderLeftColor: 'rgba(255,229,102,0.7)' },
  lrowEm: { backgroundColor: 'rgba(120,20,20,0.75)' },
  lrowDx: { borderLeftWidth: 2, borderLeftColor: C.gold },
  lrowTop: { flexDirection: 'row', alignItems: 'center', gap: 4, minWidth: 0 },
  sw: { width: 8, height: 8, borderRadius: 4 },
  flag: { fontSize: 12 },
  lname: { fontFamily: F, fontSize: 13.5, color: C.ink, flexShrink: 0.15 },   // ★ the facts (kv) give way first; the name last
  tag: { fontFamily: F, fontSize: 9.5, fontWeight: '700', paddingHorizontal: 3, borderRadius: 3, overflow: 'hidden', flexShrink: 0 },   // ★ a badge never wraps ('EMER/G')
  tagMil: { backgroundColor: '#3d5a2a', color: '#d9f2c4' },
  tagEm: { backgroundColor: '#c0392b', color: '#fff' },
  kv: { fontFamily: F, fontSize: 11, color: C.dim, flexShrink: 1, marginLeft: 4 },
  /* ★★ 12-14 THE LIST READS (Stuart: "a bit hard to read and will be almost impossible for someone with poorer eyesight"):
   *  the audit's floors — 11 pt and the lighter grey for the second line (was 9.5 pt faint), 13.5 the name, 11 the rest */
  lsecond: { fontFamily: F, fontSize: 11, color: C.dim, marginTop: 1 },
  age: { fontFamily: F, fontSize: 11, color: C.dim, minWidth: 34, textAlign: 'right' },
} as const;
