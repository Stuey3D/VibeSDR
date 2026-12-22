/**
 * MapOverlay — full-screen Leaflet maps for HFDL / Digital spots / CW spots.
 * Ported from skin v6.3.2 (lsv-hfdl / lsv-digmap / lsv-cwmap overlays).
 *
 * Architecture: react-native-webview running a self-contained HTML document for the MAP; ★★★ beta97 every map's CHROME is the
 * MAP CONTROL CARDS (MapChrome, React Native over the page — the ✕, the chips, cards and LIST; docs/v12/MAP-CONTROL-CARDS.md):
 * the page draws no bar, filter row, panels or keys of its own on any map.
 *
 * The WebView talks to the UberSDR server directly:
 *   HFDL  — polls {base}/addon/hfdl/aircraft (5s) + /groundstations (piggy-backed)
 *   DIGI/CW — own /ws/dxcluster socket. The server REQUIRES the registered
 *     session UUID (validated against /connection + User-Agent map), so the
 *     app's live sessionUuid is injected — random IDs are rejected with 400.
 *   RX position — {base}/api/description → receiver.gps
 *
 * Skin parity per map:
 *   HFDL (amber): lattice-tower GS icons, AC table popups (Alt row dropped —
 *     never populates upstream — replaced by Tracked = tracked_km), latest-
 *     flight toast, pulse glow + expanding rings, SNAP, ⓘ legend.
 *   DIGI/CW (green): band-coloured circle markers sized by SNR, filters row,
 *     ⓘ scrolling legend with arrows, 📊 stats sheet (range/countries/bands/
 *     modes with bar charts), new-spot toast, country abbreviations.
 *
 * GPU acceleration: WKWebView composites Leaflet's translate3d pan/zoom;
 * HFDL markers glide between polls on a CSS transform transition; pulse and
 * rings are pure CSS keyframes.
 */

import { SafeAreaProvider, useSafeAreaInsets } from 'react-native-safe-area-context';
import React, { useMemo, useRef, useEffect, useState, useCallback } from 'react';
import { DIGI_MODE_STYLE, DIGI_MARKER_RIM, digiModeStyle, spotsListModes, digiModeFamily } from '../utils/digiModes';
import type { LogRadio } from '../utils/logRadio';   // ★ beta92 the digi map's radio filter
import { AppState, Linking, Modal, Platform, ScrollView, StyleSheet, View, Text, TouchableOpacity, useWindowDimensions, type LayoutChangeEvent } from 'react-native';
import { useOverlay, NavRow, NavRing, useNavButton, useNavFocus } from './PanelNav';
import { tuneOffered } from '../services/airSeaTune';   // ★★★ 12-09 one TUNE rule with the web
import MapChrome, { type MapSharedProps, type MapTuneProps, type MapCardsIn, type MapCtlState, type MapLayerRow, type MapStatsSection } from './MapChrome';   // ★★★ beta97 THE MAP CONTROL CARDS
import { useAdsbBody, type AdsbBodyInput } from './AdsbLiveList';
import { useNdbBody, type NdbBodyInput } from './NdbLiveList';
import AircraftDataCredit from './AircraftDataCredit';
import { adsbGainRow, layerFamilies, fitGroupOf, fitGroups, fitMainOf, rateRows, type GainRow } from '../utils/mapChrome';
import { amStatsClean, amStatsSections, amSortRows, pageRowsClean, pageRowsAsTrack, type AmStatsIn, type PageRow,
  amStatsOf, amStatItem, amStatsSectionsWeb, amUnplaced, amListStatus, amRateRows, amLayerRows, amMapNotes, amEmptyMapWords, type AmStatAprs } from '../utils/amCards';
import { clientMapRows, shownOfWords } from '../utils/mapCeiling';   // ★★ beta98-2 the map ceiling (this device's RAM); lists say N of M
import { fitDefault } from '../utils/mapCards';
import type { ModeIconName } from '../utils/modeIcons';
import { NavCard, CardKey } from './NavCard';
import type ServersChip from './ServersChip';   // ★★★ beta96 the chip's props type (MapServersChip); beta97 draws the SERVERS card instead
import { appAlert } from './AppAlert';
import { mapBackAction, MAP_LEAVE_OFFER } from '../utils/mapExit';
import { useCoversScreen } from '../hooks/useScreenCovered';
import { WebView } from 'react-native-webview';
import { Gesture, GestureDetector, GestureHandlerRootView } from 'react-native-gesture-handler';
import { isMacHost } from '../services/macAudio';
import { CABBR } from '../assets/countryAbbr';
import { type SpotRow } from '../services/DecoderClient';
import { ensureMapPack, writeMapPage } from '../services/mapPack';
import { ensureMapglPack, readPackRange } from '../services/mapglPack';
import { PACK_READ_JS } from '../services/mapPackRead';
import { DETAIL_BYTES, detailInstalled, detailOutdated, readDetailRange } from '../services/mapglDetail';
import { pickDetailSource, type DetailSource } from '../services/mapglDetailSource';
import { dropServerDetailCache, probeServerDetail, readServerDetailRange, serverDetailUrl } from '../services/mapglServerDetail';
import { jsJson, jsStringLiteral, isAllowedHostFetchPath } from '../utils/pageSafety';
import { wsOriginFor } from '../utils/safeUrl';
// ★ The GPU map's style — embedded into the page, because the page creates its map synchronously.
import VIBEMAP_STYLE from '../../assets/mapgl/vibemap-style.json';
/* ★★★ THE SHARED BASEMAP RENDERER, AS A STRING. The app has no file server, so the only way
 *     the WebView can run the SAME map as the directory page and the server's web client is to
 *     carry the source and inject it. ★★ It CONTAINS BACKTICKS, so it may only ever be
 *     INTERPOLATED into the page template (a runtime value) — never pasted in, which would close
 *     the template literal and report the error at some unrelated comment line.
 *     Regenerate with: node scripts/gen-vibemap-source.mjs */
import { VIBEMAP_JS } from '../generated/vibemapSource';
/* ★★★ AND THE BASEMAP'S DATA, BECAUSE THE APP IS THE MAP SOURCE. The renderer asks for
 *     /mapdata/v1/<file>, which resolves against the INSTANCE (the WebView's baseUrl) — fine on a
 *     VibeServer, a 404 on an UberSDR or a KiwiSDR, which is why the HFDL map drew aircraft over a
 *     void. tier0+tier1 are embedded and served over the bridge when the instance has none.
 *     ★★ Each entry is a getter: the bytes stay in Hermes's mmapped string table until the map is
 *     actually opened, so carrying them costs install size and not memory.
 *     Regenerate with: node scripts/gen-mapdata-source.mjs */
import { MAPDATA_FILES } from '../generated/mapdataBundle';
/* ★★★ V12: THE SHARED ADS-B LAYER, AS A STRING, the same way and for the same reason as VIBEMAP_JS — it may only
 *     be INTERPOLATED into the page. Regenerate with: node scripts/gen-adsblayer-source.mjs (gen-vibemap-source runs
 *     it too). */
import { ADSB_LAYER_JS } from '../generated/adsbLayerSource';
/* ★★ V12 NDB: the shared beacon layer (web/mapkit/ndblayer.js), the same string rule — it uses the ADS-B layer's rings,
 *  so it is injected AFTER it. Regenerate with: node scripts/gen-ndblayer-source.mjs */
import { NDB_LAYER_JS } from '../generated/ndbLayerSource';
import { type NdbOverlay } from './NdbLiveList';
import { ndbMapFeed, parseNdbMapPrefs, type NdbMapPrefs } from '../services/ndb';
import AsyncStorage from '@react-native-async-storage/async-storage';
// ★★★ b101 THE AMATEUR MAP's MESSAGES · LIVE · STATION CARD · BAND / MODE chips (the web map's — docs/v12/APP-REST-PARITY.md)
import { DigiLogFollower, digiMsgWindowS, type DigiMsg } from '../services/digiMsgs';
import { avMsgCeiling, avMsgInWindow, avMsgLabel, avLogCount, avLogEndWords } from '../services/avMsgs';
import { digiMsgRowModel, digiMsgHas, amFacets, facetAllFlip, facetFlip, facetOk, amStationLines, amStationMsgs, type AmStationIn } from '../utils/amMsgs';
import { SkimLivePoller, skimRowModel, skimStatusWords, skimEmptyWords, SKIM_LIVE_PATH } from '../services/skimLive';
import { explainSpot, showRawUnder } from '../utils/amateurExplain';
import { countryForCallsign } from '../services/callsignCountry';
import { plainEnglish } from '../utils/cwVocab';
import { gridToLatLon } from '../services/grid';
import { DigiMsgRowView, SkimRowView, AmFacetRow, AmStationBody, AmCtlFoot } from './AmMsgViews';
import { parseAdsbMapPrefs, type AdsbAircraftRaw, type AdsbMapPrefs, type AdsbGainView } from '../services/adsbTypes';
import { noteFault } from '../services/faultLog';
import { nativeTrackMap, nativeSpotMap, nativeHfdlMap, type NativeTrackHandle, type NativeCard } from './nativemap';
import { isTrackKind, type TrackKind } from '../mapkit/trackKinds';   // ★★★ 12-15 every track kind on the native map
import { mapTier, tierSignalsOf, tierParams, stepDown, type MapTier } from '../mapkit/mapTier';
import { probeRender } from '../mapkit/mapProbe';
import { readNativeDeviceClass } from '../services/deviceClass';
import type { Aircraft } from '../services/SDRBackend';
/* ★★★ V12 AIS / APRS: THE SHARED SHIP AND STATION LAYER, AS A STRING (web/mapkit/tracklayer.js — the web client's same
 *     file), interpolated only, for VIBEMAP_JS's reason. Regenerate with: node scripts/gen-tracklayer-source.mjs. What
 *     each item LOOKS like is worked out in React Native (src/services/tracks.ts) and handed in with it. */
import { TRACK_LAYER_JS } from '../generated/trackLayerSource';
import { TRACK_CARD_CSS, type TrackItem, type TrackRow } from '../services/tracks';
import { planGalleryTranslate, runGalleryTranslate, galleryTranslateBanner, type GalleryTrPlan } from '../services/galleryTranslatePlan';
import { langName } from '../services/transcriber';
import { sondeAltColour, sondeBurstIcon } from '../services/sondes';   // ★★ b102 the sonde tracks' altitude KEY (web sondeAltLegend)
import { STORED_SONDE_ICON, STORED_VOR_ICON } from '../services/storedLayers';   // ★★★ beta96 maps2 the remembered sondes / VOR stations' KEY rows   // ★★★ beta96 the AIR & SEA map   // ★ V12 2026-11-02 the SHIPPING MAP
import { useFaceplate } from '../contexts/FaceplateContext';
import { controlsText } from '../constants/decoderTokens';
import { FMT_SPOT_TIME_JS } from '../utils/spotTime';
import { DIGI_FIT_JS, DIGI_FIT_MAX_ZOOM, DIGI_WINDOWS, DIGI_CLUSTER_JS } from '../utils/digiMapShared';   // ★ beta92 the digi map's FIT key
import { DIGI_STATS_JS, DIGI_WIDE_PX } from '../utils/digiMapStats';   // ★ beta92 the web's stats / legend / summary
import { MESH_ROUTE_JS } from '../utils/meshRoute';   // ★★ beta96 a mesh node's route, drawn hop by hop (ISM and AMATEUR maps)
import { legAv as legAvHtml, legVor as legVorHtml, legSd as legSdHtml, legShip as legShipHtml, legNdb as legNdbHtml, legAprs as legAprsHtml, legIsm as legIsmHtml } from '../mapkit/trackLegend';   // ★★★ 12-15 the KEY's HTML, one copy (page + native)
import { AMATEUR_JS, AM_TAB_LABEL, AM_LAYER_COLOUR, amTabs, amTabNow, amCountsOf, amListRows, amEmptyWords, amSpotsIn, amSpotKey, amRadioOk, amKeep, type AmAprsIn, type AmMeshPoint, type AmBeaconPoint, type AmLayer } from '../utils/amateurMap';
import { FirstSeen, scopeList, scopeSessionOk, sessionWindow, OTHER_RADIOS_LABEL, OTHER_RADIOS_WORDS, SESSION_ID, SESSION_RANGE, type MapScope } from '../services/mapScope';   // ★★★ beta96 the maps' scope   // ★★★ beta96 stage 7 THE AMATEUR MAP
import { digiSinceWords, type DigiTotals } from '../services/digiStations';   // ★ beta92 the window and panel keys (the pad reaches them)
/* ★★★ beta92 ONE AUTO FIT FOR EVERY MAP (Stuart 11-23: "all maps to have an auto fit that gently glides the zoom in and out
 *  like the adsb maps") — the ADS-B map's camera, shared: src/utils/mapAutoFit.ts. Every kind but HFDL (its SNAP follows
 *  the latest flight) and ADS-B (the reference, its own AUTO key). */
import { MAP_AUTOFIT_JS } from '../utils/mapAutoFit';
import { feedNotice } from '../utils/mapChrome';   // ★★★ beta97 the feed warning as the cards' notice
import { LEGEND_READ_JS, legendClean, type LegendItem } from '../utils/mapLegend';   // ★★★ beta97 the KEY inside the MAP card
import { mapPageShown, mapPageWritten, type MapPage } from '../utils/mapPage';   // ★★★ beta96 the page kept with its kind and opening
import { APRS_LEGEND, aprsIcon as aprsLegendIcon } from '../utils/aprsSymbols';   // ★ beta92 the APRS symbols' legend rows   // ★ the spot card's HH:MM:SS UTC (the slot's start)

/* ★ 'adsb' (V12 — ★★★ RETIRED beta96 stage 6: ADS-B's screen is now the AIR & SEA map, 'airsea', below; kept as the
 *  history of why it looks and behaves as it does) = VibeServer's own ADS-B 1090. HOSTED EXACTLY AS 'hfdl' IS — the same GPU path, the 'aero'
 *  profile (airports, runways), the same receiver marker, chrome and transitions — so opening it feels like
 *  opening the HFDL map (Stuart: "ASMR grade sublime"). Only the FEED differs: React Native pushes each report
 *  in (like the local spots map's pushSpots), and the shared layer draws the aircraft.
 * ★★★ AND IT IS THE MODE'S SCREEN, NOT A VIEW OF IT (Stuart, 2026-10-24: "when ADS-B is selected the waterfall drops
 *  and the full-screen map is on, an Exit ADS-B button is at the top of the screen, same as our HFDL map exit").
 *  So where HFDL's key reads "← SDR" and only puts the map away, this one reads EXIT ADS-B and its onClose LEAVES THE
 *  MODE (SDRScreen exitAdsb) — the key, Android back, and a pad's or keyboard's Back alike. The live list in the
 *  bottom-left (AdsbLiveList) is React Native's, over the page. */
/* ★★ NDB (V12) — since beta96 (docs/v12/ONE-MAP.md stage 8) a live state of the AIR & SEA map ('airsea'): EXIT NDB leaves
 *  the mode, the shared beacon layer joins the page's map (the beacons at their published positions, each with a 3-bar
 *  meter; ADS-B's NM rings), and the NAVAIDS tab's body is NDB's (NdbLiveList useNdbBody). The 'ndb' page is retired. */
/* ★★ 'ais' (V12) = VibeServer's AIS MODE — ADS-B's shape exactly: the map IS the mode's screen, its key reads EXIT AIS and
 *  leaves the mode (SDRScreen exitAis). 'aprs' = the APRS decoder's station map (the box's MAP key); CLOSE MAP goes back to
 *  the box and the decoder carries on. Both draw with the shared track layer, fed by React Native (no socket of the
 *  page's own), with React Native's live list bottom-left (TrackLiveList). */
/* ★ 'dsc' (V12) = the DSC box's MAP: the positions sent in DSC calls, on the same track layer (pins coloured by level, the
 *  call's own line as the card); CLOSE MAP goes back to the box and the decoder carries on. */
/* ★ 'ism' (V12, 2026-10-27) = the ISM box's MAP: Meshtastic / MeshCore nodes and anything else ISM lists with a position,
 *  on the same track layer (docs/v12/LORA-MESH.md). */
/* ★ 'navtex' (V12, 2026-11-01) = the NAVTEX stations received (the NAVTEX box's MAP and the gallery): this server's
 *  gallery folded per station (src/services/navtexMap.ts), on the track layer, with great-circle lines from the receiver. */
/* ★ 'sondes' (V12) = the SONDES box's MAP: RS41 radiosondes at their last position, a chosen one's track (from the
 *  report — services/sondes.ts), on the same track layer; CLOSE MAP goes back to the box and the mode carries on. */
/* ★ 'avdata' (V12, 2026-11-16) = the DATALINK box's MAP: the ACARS / VDL2 aircraft whose messages carried a position the
 *  server is sure of (ADS-C, FMS reports, the airline layouts — vibe_acars_apps.h), on the same track layer
 *  (services/aviation.ts avTrackItems); CLOSE MAP goes back to the box and the mode carries on. */
/* ★ 'vormap' (V12, beta93) = the VOR / ILS MAP mode's screen (docs/v12/VOR-MAP.md): every station heard at its published
 *  position, a VOR's radial towards the receiver and the FIX where radials cross (services/vorMap.ts), on the same track
 *  layer; EXIT VOR MAP leaves the mode and gives the receiver back, as NDB's. */
/* ★★★ 'airsea' (V12 beta96, docs/v12/ONE-MAP.md) = THE AIR & SEA MAP: the aviation map ('avdata') and the shipping map
 *  ('ais' / 'navtex' / 'dsc') as ONE page — aircraft on the ADS-B layer (made when the first one arrives), ships, DSC,
 *  NAVTEX and the sea areas on the track layer. The page is built once; whose camera it is is pushed in (__trkCamera) from
 *  the current mode on every change, and the ✕ (beta97: the map cards' — React Native) wears the current mode's exit on
 *  every render — never baked into the page, so a mode change while it is open can never leave it wearing the old mode
 *  (Mac Ha 11-26). */
export type MapKind = 'hfdl' | 'digi' | 'cw' | 'ais' | 'aprs' | 'dsc' | 'ism' | 'navtex' | 'sondes' | 'avdata' | 'vormap' | 'airsea';

interface MapOverlayProps {
  visible: boolean;
  kind:    MapKind | null;
  baseUrl: string;          // http(s)://host — used for fetch + ws URLs
  /** ★★ The RADIO's own address (http(s)://host/r/<id> behind a front door) — ADS-B trails and the owner's logos live
   *  on the radio, and the door answers /adsb/… with its own page (2026-10-25). Absent = baseUrl. */
  radioUrl?: string;
  /** Registered session UUID — required by /ws/dxcluster validation. */
  sessionUuid: string;
  onClose: () => void;
  /** On-device-decoder mode (Local/Kiwi): spots come from the localhost shim's
   *  /ws/dxcluster carrying a Maidenhead grid (not lat/lon, no /api/description),
   *  so the WebView converts grid→lat/lon and the RX position is injected. */
  local?:   boolean;
  /** ws://127.0.0.1:<port> of the local shim/sidecar (local mode). */
  wsBaseOverride?: string | null;
  /** Injected receiver position (Kiwi gps / device GPS / picked city). 0,0 =
   *  Null Island = location unknown → the map offers a "set location" button. */
  rxLat?:   number | null;
  rxLon?:   number | null;
  /** local mode: user tapped "set location" (no GPS) → open the RN city picker. */
  onPickCity?: () => void;
  /** Server (Kiwi) dropped/kicked us while the map is open → show a warning over
   *  the map with Back-to-instances / Retry / Ignore (stay on the map). */
  disconnected?: boolean;
  onBackToList?: () => void;
  onRetry?: () => void;
  /** ★ kind 'airsea' while ADS-B is live: the latest report's aircraft, in the SERVER's field names (the shared layer's input). */
  adsbAircraft?: AdsbAircraftRaw[] | null;
  /** ★ kind 'airsea' while ADS-B is live: the receiver is dropping samples (adsbTypes adsbCaptureWarning), or null. */
  adsbCapture?: { short: string; rest: string } | null;
  /** ★★ kind 'airsea' while ADS-B is live: the server's feed warning (AdsbReport.feedWarn — full gain and hearing little), or empty. */
  adsbFeedWarn?: string;
  /** ★ kind 'airsea' while ADS-B is live: the same report in the app's shape, ranged from the receiver — the live list's rows. */
  adsbList?: Aircraft[];
  /** kind 'airsea' while ADS-B is live: a report has arrived (the list then says "no aircraft yet", not "taking the receiver to 1090"). */
  adsbStarted?: boolean;
  /** ★★ kind 'airsea' while ADS-B is live: the GAIN key (adsbTypes adsbGainView) — null/absent = no key (no gain list, owner-fixed, or unknown). */
  adsbGain?: { view: AdsbGainView | null; steps: readonly number[]; onAuto: () => void; onSet: (tenthDb: number) => void } | null;
  /** ★★ V12 NDB — since beta96 on the AIR & SEA map ('airsea') while NDB is live: the report, the readings kept, Find /
   *  stats and their answers (NdbLiveList useNdbBody, the NAVAIDS tab's body). */
  ndb?: NdbOverlay | null;
  /** ★ kinds 'ais' / 'aprs': the items on the map (each with its icon, label and card — tracks.ts aisItems / aprsItems),
   *  the live list's rows, its status line and empty text, and the AIS safety strip. */
  trk?: { items: TrackItem[]; rows: TrackRow[]; status: string; empty: string; safety?: string[];
          /** ★ V12 beta91 the aviation map: a row shows the aircraft data — the list carries its ODC-By notice */
          credit?: boolean;
          /** ★ beta96 stage 8 the AIR & SEA map's NDB chip: false = no beacons on the map (the list stays — it is the mode's) */
          ndbShown?: boolean;
          /** One item's track for its card: [lat, lon] oldest first ([] = none). */
          trail: (key: string) => Promise<[number, number][]>;
          /** Find this item when the map opens (a row tapped in the APRS box); '' = none. */
          focus?: string;
          /** ★ V12 the time filter (TrackLiveList's keys): the ranges offered, the one chosen, and the screen's handler. */
          ranges?: Array<{ id: string; label: string; words: string }>; range?: string; onRange?: (id: string) => void; rangeHint?: string;
          /** ★★ V12 2026-11-01 the NAVTEX map: its layer keys, a card's gallery text (fetched when it opens), and TRANSCRIBE's
           *  TRANSLATE TO for the gallery's own TRANSLATE in the card ('' = the phone's language). */
          toggles?: Array<{ id: string; label: string; words: string; n?: number; colour?: string; live?: boolean; others?: string[]; group?: string; nOther?: number; nPos?: number }>;   // ★★★ beta97 live / others = LAYERS' LIVE badges (mapChrome liveBadges)
          toggled?: Record<string, boolean>; onToggle?: (id: string, on: boolean) => void;   // ★★★ beta96 SHOW counts + dots
          /** ★ beta95 the map's padded view [s, w, n, e], rounded to 2° (the sea areas in view are sent — seaCompose's view) */
          onView?: (box: [number, number, number, number]) => void;
          cardText?: (file: string) => Promise<{ ok: boolean; text: string }>; translateTo?: string;
          /** a line over the map (the warnings index being built) — '' = none */
          note?: string;
          /** ★ V12 2026-11-16 the AVIATION MAP's AIRPORTS layer: the basemap profile ('aero' | 'aero-plain'), switched live */
          profile?: string;
          /** ★★★ beta96 THE AIR & SEA MAP (liveMaps.ts): the title and the exit key, computed from the current mode */
          title?: string; exitLabel?: string;
          /** ★★★ 12-14 the ✕'s words where the kind's own would be wrong (DV ID's map on the 'dsc' page) */
          exitWords?: string;
          /** ★★ beta96 whose camera: the ADS-B layer's (aviation live) or the shared auto fit's (ships, NAVTEX live) */
          camera?: 'aircraft' | 'track';
          /** ★★★ beta97 the live mode (liveMaps LiveMode) — FIT TO's default layer (mapChrome fitMainOf) */
          fitMode?: string;
          /** ★★ beta96 the list's tabs, the AIRCRAFT sort, the MESSAGES filter (TrackLiveList) */
          tabs?: Array<{ id: string; label: string; n: number }>; tab?: string; onTab?: (id: string) => void;
          sort?: string | null; onSort?: (s: string) => void; filter?: string; onFilterClear?: () => void;
          /** ★★★ 12-14 ONE AIRCRAFT LIST with ADS-B live: the keys in order, the live rows (adsb:<hex>) among the rest (MapChrome ListIn.order) */
          order?: string[];
          /** ★★★ 11-30 THE PAGES (MapChrome ListIn): what the rows are ("aircraft"), the true count, the chip's count, the
           *  list's context (tab · sort · filter), more past the end (MESSAGES' older pages: the last page asks — onBeyond) */
          noun?: string; total?: number; count?: number; ctx?: string; beyond?: boolean; onBeyond?: () => void; fetching?: string;
          /** ★ the list's end words (its last page): why it stops — the device's ceiling, older on the server */
          more?: string;
          /** ★★ beta96 what the sort key orders, for a screen reader ('aircraft' when absent; the mesh maps' 'nodes') */
          sortWhat?: string;
          /** ★ beta96 a row chosen (an aircraft → MESSAGES filtered to it) */
          onPick?: (key: string) => string | void } | null;
  /** ★★★ beta97 THE MAP CONTROL CARDS' inputs the screen works out (SDRScreen — the web's asCardsSync): SERVERS, the gain
   *  row, STATS, RATE, HEALTH / TIME, the mini waterfall, SOURCES. Track maps only. */
  cards?: MapCardsIn | null;
  /** ★★★ beta96 (Stuart 11-26) THE SHARED TUNER line + CHAT over a full-screen map that holds the radio (MapChrome's pill) — null =
   *  not shown (an unshared dial, a one-listener server, a viewer). */
  shared?: MapSharedProps | null;
  /** ★★★ beta96 the TUNE chip and its list (airSeaTune.ts rows) — null / one row = none. */
  tune?: MapTuneProps | null;
  /** ★★★ beta96 THE DIAL LOCK: the reason ('' = free) the radio may not be moved now, and whether this map's EXIT moves it.
   *  EXIT, Android back and the TUNE chip are refused with `onDialLocked(why)` while it holds; never the map itself. */
  dialLock?: { why: string; exitMoves: boolean; onDialLocked: (why: string) => void } | null;
  /** ★ The screen's safe-area insets, MEASURED BY THE PARENT — the hook reads 0 inside a Modal (BrowserOverlay). */
  safeInsets?: { top: number; bottom: number; left: number; right: number };
  /** ★ V12 drawn over the map, last (on top): the second server's card (Stuart, 2026-10-30: "the 2nd server chip control
   *  should also be accessible here too … with the ability to minimise it the same as in waterfall mode"). */
  overlay?: React.ReactNode;
  /** ★★ V12 THE ONLY MODE: this map's mode is the receiver's only one — the note, and CLOSE MAP in place of its EXIT. */
  only?: string;
  /** ★★★ beta96 (Stuart 11-27, Almere: "i'd be stuck and need to force quit the app to exit the server") THE SERVERS CHIP ON
   *  THE MAP — the waterfall's own chip (the same props, SDRScreen's one object), tucked to its edge tab. Always drawn when
   *  given, whatever EXIT says and whatever the dial lock says: leaving the server is not tuning. */
  servers?: MapServersChip | null;
  /** ★★★ beta96 A MAP-LOCKED RADIO (mapExit.mapLockedMode): the map is its only screen — EXIT reads LEAVE SERVER (onClose
   *  leaves the server) and Back leaves the server; no CLOSE MAP to a waterfall the listener can do nothing with. */
  leaveServer?: boolean;
  /** ★★★ b102 (GitHub #77) the connected VIBESERVER's address, when the map may stream ITS High Detail pack: with no current copy
   *  on this phone and the pack on the server, the detail tiles are read from the server by byte range (mapglServerDetail.ts).
   *  Absent for every other kind of receiver and for on-device sessions — the map is then exactly as before. */
  detailServer?: string | null;
  /** ★★ V12 beta90 THE DIGI MODES MAP (kind 'digi'): this server keeps stations (stations.json) — the age filter offers the
   *  server's windows and tells onDigiWindow when it changes; the stations come in through `spots`. */
  storeWindows?: boolean;
  onDigiWindow?: (w: string) => void;
  /** ★★ V12 beta90 APRS on the DIGI MODES MAP: the APRS box's stations (digiMap.ts DigiAprsPoint shape), and a key to open on. */
  aprsPoints?: unknown[] | null;
  /** ★★★ beta96 stage 7 THE AMATEUR MAP (kind 'digi', the server's): MESH, BEACONS and the live layer (src/utils/amateurMap.ts). */
  amateur?: { mesh: AmMeshPoint[]; beacons: AmBeaconPoint[]; live: AmLayer | ''; opened?: AmLayer | '' } | null;
  /** ★★★ beta96 the AMATEUR map's OTHER RADIOS ON THIS SERVER switch (mapScope.ts): this radio's id, whether the switch is
   *  drawn (2+ sources), its state and the screen's setter (remembered there). null = no switch. */
  amScope?: { mine: string; offered: boolean; others: boolean; onOthers: (on: boolean) => void } | null;
  /** ★★★ b101 this server's own HTTP for the AMATEUR map's MESSAGES (digimsgs.json) and LIVE (skimlive.json): a path + query
   *  → its JSON, with the read auth (never the Worker). null = neither (not a VibeServer). */
  amHttp?: ((path: string) => Promise<{ ok: boolean; status: number; json: unknown }>) | null;
  aprsFocus?: string;
  /** ★★ V12 beta90 a caller's overlay on the DIGI MODES MAP (digiMapShared.ts DigiMapOverlay — a satellite pass). */
  digiOverlay?: unknown | null;
  /** ★★ V12 beta92 THE RADIO FILTER on the DIGI MODES MAP (src/utils/logRadio.ts): the server's radios that hold stations
   *  in the window — null (fewer than two) draws no control. A view: a station with no radio shows under every radio. */
  digiRadios?: LogRadio[] | null;
  /** ★★ beta92 the window the map opened on (its 1H · 24H · 7D · 30D · ALL keys), where the server keeps stations. */
  digiWindow?: string;
  /** ★★ beta92 the station store's own counts for the TOTALS (digiStations.ts DigiTotals) — null on a server with no store. */
  digiTotals?: DigiTotals | null;
}

// ── HTML document builder ─────────────────────────────────────────────────────

/** ★ beta92 what a track map's auto fit keeps in view, in its FIT key's words ("every ship and the receiver"). */
function trkWhat(kind: MapKind): string {
  return kind === 'ais' || kind === 'airsea' ? 'ship' : kind === 'dsc' ? 'position' : kind === 'ism' ? 'node' : kind === 'sondes' ? 'sonde' : kind === 'vormap' ? 'navaid heard' : 'station';
}

function buildHtml(
  kind: MapKind, baseUrl: string, uuid: string,
  opts?: { local?: boolean; wsBase?: string | null; rxLat?: number | null; rxLon?: number | null; gl?: boolean; detail?: boolean; glBase?: string;
          /** kind 'airsea' while ADS-B is live: the in-map toggles as this device last left them. */
          adsbPrefs?: AdsbMapPrefs; radioUrl?: string; ndbPrefs?: NdbMapPrefs;
          /** ★ V12 kind 'digi': the modes THIS server decodes (vibeserver.json spotModes) — the filter and the legend. */
          spotModes?: string[];
          /** ★★ V12 THE ONLY MODE: the note ("ADS-B only on this receiver") — the EXIT key becomes CLOSE MAP. */
          only?: string;
          /** ★★★ beta96 a map-locked radio: the EXIT key is LEAVE SERVER (mapExit.mapExitKey). */
          leave?: boolean;
          /** ★★ V12 beta90 kind 'digi': the server keeps stations — its windows in the age filter. */
          storeWindows?: boolean;
 },
  /** ★★ The user's colours as rgb TRIPLETS (2026-10-12): `x` text (lifted for contrast), `k` controls, `kt` controls as
   *  a legend. The page is rebuilt when they change — and they can only change from the menus, after leaving this
   *  screen (Stuart: "to change the colour of the map means youd have to exit its screen anyway"). */
  ink: { x: string; k: string; kt: string } = { x: '255,180,60', k: '255,160,0', kt: '255,200,80' },
): string {
  const local = !!opts?.local;
  /* ★ V12: the spots map's filter and legend list the modes THIS server decodes (vibeserver.json spotModes) — never a mode
   *  it cannot spot (a dead filter choice). Not said (UberSDR, on-device FT8): the style table's. */
  const esc = (v: string) => v.replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));
  const legendModes: string[] = spotsListModes(opts?.spotModes && opts.spotModes.length ? opts.spotModes : Object.keys(DIGI_MODE_STYLE));   // ★ beta91: not PSKW
  const storeWindows = !!opts?.storeWindows;
  /* ★★★ beta97 EVERY MAP IS ON THE MAP CARDS (Stuart: "ALL maps on the cards, no old map chrome left"): the track maps (their
   *  own host), the AMATEUR map, the on-device FT8 map and an UberSDR's HFDL / spots / CW maps — none has a bar, a filter
   *  row, statistics panels or keys of its own in this page; MapChrome (React Native) holds them all. */
  const CARDS = !(kind === 'ais' || kind === 'aprs' || kind === 'dsc' || kind === 'ism' || kind === 'navtex' || kind === 'sondes' || kind === 'avdata' || kind === 'vormap' || kind === 'airsea');   // = !isTrk (below)
  /* ★★★ THE GPU MAP (vibemapgl.js, route B): MapLibre GL JS in this same WebView, drawing our own
   *  tiles from <documents>/mapgl/. The page's HFDL / spots code is unchanged — vibemapgl-compat.js
   *  answers its Leaflet calls with the GPU map underneath. Off (gl false) = today's Leaflet page. */
  const gl = !!opts?.gl;
  /* ★ Where the GPU map's files are, relative to this page: <documents>/mapgl/ on iOS, the APK's unpacked
   *  bundle (mapgl-bundled/) on Android — see ensureMapglPack. Only ever our own fixed folder names. */
  const glBase = /^[a-z-]+\/$/.test(opts?.glBase ?? '') ? opts!.glBase! : 'mapgl/';
  const base = baseUrl.replace(/\/+$/, '');
  const wsBase = local && opts?.wsBase ? opts.wsBase.replace(/\/+$/, '') : base.replace(/^http/, 'ws');
  const rxLat = Number.isFinite(opts?.rxLat as number) ? (opts!.rxLat as number) : 0;
  const rxLon = Number.isFinite(opts?.rxLon as number) ? (opts!.rxLon as number) : 0;
  /* ★★ CONTENT SECURITY POLICY. This page is a file:// document that may read its sibling files, and it draws
   *  text from servers. If anything ever slips past esc(), the policy keeps an injected script from loading code
   *  or sending what it reads anywhere: scripts only inline / beside the page / Leaflet's CDN; connections only
   *  to files beside it and to THIS receiver's spot socket. MapLibre needs blob: for its worker and decoded
   *  images. ★ Every source the page uses today is listed — check here first if a map layer goes missing. */
  const wsOrigin = wsOriginFor(wsBase);
  const CSP = [
    "default-src 'none'",
    "script-src 'unsafe-inline' file: blob: https://unpkg.com",
    "style-src 'unsafe-inline' file: https://unpkg.com",
    'img-src file: data: blob: https://unpkg.com',
    'font-src file: data:',
    `connect-src file: data: blob:${wsOrigin ? ' ' + wsOrigin : ''}`,
    'worker-src blob: file:',
    'child-src blob:',
    "base-uri 'none'",
    "form-action 'none'",
  ].join('; ');
  const isHfdl = kind === 'hfdl';
  const isTrk = kind === 'ais' || kind === 'aprs' || kind === 'dsc' || kind === 'ism' || kind === 'navtex' || kind === 'sondes' || kind === 'avdata' || kind === 'vormap' || kind === 'airsea';   // ★ V12 AIS / APRS / DSC / ISM — the shared track layer
  /* ★★ THE AIRCRAFT MAPS SHARE ONE LOOK: ADS-B wears HFDL's amber-black page, its 'aero' basemap and its chrome.
   *  `aero` is the look; `isHfdl` stays for what is HFDL's alone (SNAP, the ground stations, the flight toast). */
  const aero = isHfdl;
  /* ★★★ THE MAP'S MENUS FOLLOW THE USER'S COLOURS (Stuart, 2026-10-12: "yes colours apply everywhere"; the map:
   *  "to change the colour of the map means youd have to exit its screen anyway"). They were HFDL amber and spots
   *  green. Now TEXT (titles, counts, labels, popups, stats) = the text colour (`T.x`); KEYS, selectors, borders,
   *  scrollbars = the controls colour (`T.k`, legends `T.kt`). ★ KEPT, because they MEAN something: the spot-age and
   *  signal-strength dots, the band colours, the aircraft's yellow selection ring and its signal meter. The
   *  near-black page tint per map (amber-black HFDL, green-black spots) is a background, kept. */
  const T = { bg: aero ? '#090602' : '#060906', x: ink.x, k: ink.k, kt: ink.kt };

  /* ★★ the page's ⓘ legend sections — shared by their own maps and (beta96) the AIR & SEA map, which shows the aviation and
   *  maritime ones always and NDB / VOR / SONDES only while that mode is live (__legLive) */
  /* ★★★ 12-15 one copy (src/mapkit/trackLegend.ts): the page draws these, the native track map reads the same HTML for its KEY */
  const legAv = legAvHtml(), legVor = legVorHtml(), legSd = legSdHtml(), legShip = legShipHtml(), legNdb = legNdbHtml();
  /* ★★★ beta96 maps2 the REMEMBERED sondes / VOR stations (storedLayers.ts — the gallery's day cards): their KEY rows, shown only
   *  while such items are on the map ('sds:' / 'vos:' keys, as the live sections are) */
  const legStored = (k: string, ic: string, words: string) => `<div class="lgLive" data-l="${k}" style="display:none"><div class="lg-row"><span style="display:inline-flex">${ic}</span><span>${words}</span></div></div>`;
  const airSeaLegend = () => `<div class="lgLive" data-l="ndb" style="display:none">${legNdb}</div><div class="lgLive" data-l="vor" style="display:none">${legVor}</div>`
    + `<div class="lgLive" data-l="sondes" style="display:none">${legSd}</div>`
    /* ★★ b102 PARITY (web main.ts sondeAltLegend): the sonde tracks are coloured by altitude — their KEY, shown while any track
     *  is drawn (TRACKS on). The card's bar draws its stops as equal blocks, so the stops are EVEN: 24 × 1.5 km = 0–36 km (the
     *  colour holds from 35 km), and the axis 0 / 12 / 24 / 36 km falls exactly on them. */
    + `<div class="lgLive" data-l="sdtrk" style="display:none"><div class="lg-sec">SONDE TRACKS \u00b7 ALTITUDE</div>`
    + `<div class="lg-row"><span>Coloured by height: the aircraft colours to 12 km, then on to 35 km</span></div>`
    + `<div class="bar" style="background:linear-gradient(90deg,${Array.from({ length: 24 }, (_, i) => sondeAltColour(i * 1500 + 750)).join(',')})"></div>`
    + `<div class="ax"><span>0</span><span>12</span><span>24</span><span>36 km</span></div>`
    + `<div class="lg-row"><span style="display:inline-flex">${sondeBurstIcon(30000).html.replace('width="16" height="16"', 'width="11" height="11"')}</span><span>Where a falling sonde burst (its highest point)</span></div></div>`
    + legStored('vos', STORED_VOR_ICON.html.replace('width="20" height="18"', 'width="16" height="14"'), 'VOR / localiser remembered by this server (7 days) &mdash; fainter as it ages')
    + legStored('sds', STORED_SONDE_ICON.html.replace('width="20" height="22"', 'width="14" height="15"'), 'Radiosonde remembered by this server (24 h) &mdash; fainter as it ages')
    + `${legAv}${legShip}`;
  return `<!DOCTYPE html>
<html><head>
<meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="${CSP}">
<meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no, viewport-fit=cover">
<link rel="stylesheet" href="https://unpkg.com/leaflet@1.9.4/dist/leaflet.css">
<script src="https://unpkg.com/leaflet@1.9.4/dist/leaflet.js"></script>
<script>${VIBEMAP_JS}</script>
${kind === 'avdata' || kind === 'airsea' ? `<script>${ADSB_LAYER_JS}</script>` : ''}
${!isHfdl ? `<script>${MAP_AUTOFIT_JS}</script>` : ''}
${kind === 'airsea' ? `<script>${NDB_LAYER_JS}</script>` : ''}
${isTrk ? `<script>${TRACK_LAYER_JS}</script>` : ''}
${gl ? `<link rel="stylesheet" href="${glBase}vendor/maplibre-gl.css"><script src="${glBase}vendor/maplibre-gl.js"></script><script src="${glBase}vendor/pmtiles.js"></script><script src="${glBase}vendor/vibemapgl.js"></script><script src="${glBase}vendor/vibemapgl-compat.js"></script>` : ''}
<style>
  html,body{margin:0;padding:0;height:100%;background:${T.bg};overflow:hidden;}
  /* ★★ b102 THE SAFE AREA, from BOTH sides (beta101 on an Android 15 phone, 3-button nav): the page's own bottom pieces (the
     toast, the credits, the stats sheet) sat under the navigation bar. Android's WebView does not report the system bars
     through env(safe-area-inset-*) the way iOS's does, so React Native hands the page the insets it measured (--rnT/R/B/L,
     pushSafeInsets — the window's, so rotation / split screen / a cutout in landscape follow) and the page takes the larger
     of the two. iOS: both agree, nothing moves. Every inset below reads these, never env() directly. */
  :root{--saT:max(env(safe-area-inset-top,0px),var(--rnT,0px));--saR:max(env(safe-area-inset-right,0px),var(--rnR,0px));
    --saB:max(env(safe-area-inset-bottom,0px),var(--rnB,0px));--saL:max(env(safe-area-inset-left,0px),var(--rnL,0px));}
  /* ★ Every size here went up 2 px on 2026-09-27 (Stuart: the legend was a strain, "all fonts could be
     a little bigger"). On a Mac the iPad app is shown at 77 %, so 10 px was landing near 7.7. */
  /* ★★★ NOTHING ON THIS PAGE IS SELECTABLE OR DRAGGABLE. On a Mac the iPad app gets mouse presses as
     TOUCHES; a press held a moment is a long-press, which selected the page's text and LIFTED it — so
     grabbing the map dragged a ghost of the count and the zoom buttons instead (Stuart, 2026-09-27,
     build 344). Leaflet cancelled every touchstart, so that path never opened; MapLibre does not. */
  *{-webkit-user-select:none;user-select:none;-webkit-touch-callout:none;-webkit-user-drag:none;}
  select{-webkit-user-select:auto;user-select:auto;}
  body{display:flex;flex-direction:column;font-family:'Courier New',monospace;}
  #map{flex:1;position:relative;overflow:hidden;background:${T.bg};}
  /* ★★★ THE MAP'S BACKDROP IS THE BASEMAP'S COLOUR, NOT THE APP'S. This was ${T.bg} — near
     black — behind a LIGHT basemap, so every tile that had not arrived yet showed as a black
     hole. Stuart, 2026-09-26: "there were black tiles and it looked unsightly", and later "it
     still renders in with the black boxes anyway".
     ★★ THAT IS WHAT THE PREFETCHING WAS FOR, AND IT NEVER WORKED — a flyTo arcs through
     positions and zooms that no fixed warm-up can predict, so the gaps appeared regardless. We
     were breaching OpenStreetMap's usage policy to paper over a CSS colour, and it got us
     blocked (2026-09-26). A tile that has not loaded now looks like unrendered land instead of
     a hole, which costs one line and works whatever the tiles are doing.
     ★ #f2efe9 is the standard OSM land colour, so a gap reads as map rather than as damage. */
  #lmap{position:absolute;inset:0;background:#f2efe9;}
  /* ── GPU hints — markers glide between updates on the compositor ── */
  .leaflet-pane{will-change:transform;}
  /* ★★★ NO PER-MARKER will-change. It promotes EVERY marker to its own compositor layer, and
     on a busy receiver that is 600+ layers — far past any browser's budget. The symptom is
     unmistakable once you know it: Stuart, 2026-09-27, "the map only updates one aircraft at a
     time". That is not the code updating them in sequence; it is the browser only managing one at
     a time, each setLatLng forcing its own style recalculation and composite, so a single pass
     takes seconds and you watch them move in single file.
     ★★ The transition stays — that is the gliding Stuart wants — but the compositor decides what
     to promote, which is what it is good at. The pane above still gets the hint, once, for all of
     them together.
     ★ body.nog kills the transition outright while zooming, and now also when there are simply
     too many aircraft to animate honestly — see AC_GLIDE_MAX. */
  .leaflet-marker-icon.glide{transition:transform 2.2s linear;}
  body.nog .leaflet-marker-icon.glide{transition:none;}
  body.nogmany .leaflet-marker-icon.glide{transition:none;}
  .leaflet-fade-anim .leaflet-tile{will-change:opacity;}
  /* skin map theming */
  .leaflet-tile{filter:brightness(0.65) saturate(0.7);}
  .leaflet-popup-content-wrapper{background:rgba(${aero ? '9,6,2' : '6,9,6'},0.96);border:1px solid rgba(${T.k},0.30);color:rgba(${T.x},0.90);font-family:'Courier New',monospace;font-size:13px;border-radius:8px;}
  .leaflet-popup-tip{background:rgba(${aero ? '9,6,2' : '6,9,6'},0.96);}
  .leaflet-popup-close-button{color:rgba(${T.kt},0.50)!important;}
  .leaflet-popup-content{margin:10px 12px;font-family:'Courier New',monospace;}
  .leaflet-control-zoom a{background:rgba(${aero ? '9,6,2' : '6,9,6'},0.90);color:rgba(${T.kt},0.70);border-color:rgba(${T.k},0.20);}
  .leaflet-bottom{padding-bottom:max(8px,var(--saB));}
  .leaflet-control-attribution{background:rgba(${aero ? '9,6,2' : '6,9,6'},0.70);color:rgba(${T.x},0.25);font-size:10px;}
  /* ★ THE GPU MAP'S CONTROLS WEAR THE SAME CLOTHES as the Leaflet ones above — same colours, font and
   *  sizes — so switching renderer does not restyle the page. */
  .maplibregl-popup-content{background:rgba(${aero ? '9,6,2' : '6,9,6'},0.96);border:1px solid rgba(${T.k},0.30);color:rgba(${T.x},0.90);font-family:'Courier New',monospace;font-size:13px;border-radius:8px;padding:10px 12px;}
  .maplibregl-popup-anchor-bottom .maplibregl-popup-tip,.maplibregl-popup-anchor-bottom-left .maplibregl-popup-tip,.maplibregl-popup-anchor-bottom-right .maplibregl-popup-tip{border-top-color:rgba(${aero ? '9,6,2' : '6,9,6'},0.96);}
  .maplibregl-popup-anchor-top .maplibregl-popup-tip,.maplibregl-popup-anchor-top-left .maplibregl-popup-tip,.maplibregl-popup-anchor-top-right .maplibregl-popup-tip{border-bottom-color:rgba(${aero ? '9,6,2' : '6,9,6'},0.96);}
  .maplibregl-popup-anchor-left .maplibregl-popup-tip{border-right-color:rgba(${aero ? '9,6,2' : '6,9,6'},0.96);}
  .maplibregl-popup-anchor-right .maplibregl-popup-tip{border-left-color:rgba(${aero ? '9,6,2' : '6,9,6'},0.96);}
  .maplibregl-popup-close-button{color:rgba(${T.kt},0.50);font-size:16px;}
  .maplibregl-ctrl-group{background:rgba(${aero ? '9,6,2' : '6,9,6'},0.90);border:1px solid rgba(${T.k},0.20);}
  .maplibregl-ctrl-group button+button{border-top:1px solid rgba(${T.k},0.20);}
  .maplibregl-ctrl-group button .maplibregl-ctrl-icon{filter:invert(0.7) sepia(1) saturate(3) hue-rotate(-10deg);opacity:0.7;}
  .maplibregl-ctrl-attrib,.maplibregl-ctrl-attrib.maplibregl-compact{background:rgba(${aero ? '9,6,2' : '6,9,6'},0.70);color:rgba(${T.x},0.45);font-size:10px;}
  .maplibregl-ctrl-attrib a{color:rgba(${T.x},0.55);}
  .maplibregl-ctrl-attrib-button{filter:invert(0.7) sepia(1) saturate(3) hue-rotate(-10deg);opacity:0.55;}
  /* skin lsv-hfdl pulse + rings (verbatim keyframes) */
  /* ★★★ THE PULSE WEARS THE MARKER'S OWN COLOUR. It was a fixed yellow (and a cyan ring), and the
     station only took its signal-strength colour once the NEXT flight moved the glow on — which on
     a busy HFDL server is after the map has already flown somewhere else, so the colour that
     answers "how well did I hear it?" was never seen (Stuart, 2026-09-29). --pc is set on the
     marker element to the SAME rgb the icon is drawn in (gsTone / acTone), so the pulse, the ring
     and the settled icon are one colour from the first frame. */
  /* ★★★ THE PULSE ONLY FADES — IT NEVER REPAINTS (2026-10-13, Moto G35 HFDL map). It used to animate
     filter:drop-shadow on the marker itself: a filter cannot be composited, so every frame re-rasterised
     the glow AND every aircraft sharing its layer. Two pulses (the newest flight and its station) halved
     the whole map's frame rate — 27 fps idle with ~220 aircraft, 53 with the pulses off (measured in the
     WebView). Now the full glow is drawn ONCE on a copy of the icon behind it (.pglow, added by setPulse)
     and only that copy's OPACITY animates — the compositor's job, no repaint. Same colour, same 1.2 s
     breathing: faint at the ends, full at the middle.
     ✗ No filter on the marker element itself: a parent filter would flatten the fading child back into
       a repaint every frame. */
  @keyframes pglow{0%,100%{opacity:0.15;}50%{opacity:1;}}
  .pglow{position:absolute;left:0;top:0;width:100%;height:100%;pointer-events:none;z-index:-1;
    filter:drop-shadow(0 0 10px rgba(var(--pc,255,240,60),1)) drop-shadow(0 0 18px rgba(var(--pc,255,240,60),0.7));
    animation:pglow 1.2s ease-in-out infinite;will-change:opacity;}
  @keyframes ring{0%{transform:translate(-50%,-50%) scale(1);opacity:0.8;}100%{transform:translate(-50%,-50%) scale(3);opacity:0;}}
  .ring{position:absolute;pointer-events:none;z-index:650;width:26px;height:26px;border-radius:50%;border:2px solid;transform:translate(-50%,-50%);animation:ring 1.4s ease-out 3;will-change:transform,opacity;}
  .ring-ac,.ring-gs{border-color:rgba(255,240,60,0.85);}
  /* ── toast — skin lsv-hfdl-toast / lsv-smap-toast ── */
  /* ★★★ THE PILL LIVES IN A LANE THAT STOPS SHORT OF THE ZOOM STACK. It was centred with
     left:50% + translateX(-50%) and max-width:90vw, so a long ground station ("AMX020 via
     Riverhead, New York, USA just now") ran full width UNDER the +/- buttons (Stuart, 2026-09-29,
     iPhone, VibeSDR 11 B2). Now left/right define a lane — the right edge clears the zoom control
     (Leaflet: 10 px margin + 34 px wide; MapLibre's is 29 px) plus an 8 px gap — and auto margins
     centre the pill inside it, sized to its content.
     ★★ The three parts are FLEX ITEMS so only the STATION gives way: callsign and age never
     shrink, the station ellipsises — and showToast first drops it to its first part ("Riverhead")
     when the whole name will not fit. ★ The ⓘ legend sits ABOVE this lane (bottom 44 px), so the
     left side needs only the ordinary 10 px margin. */
  #toast{position:absolute;bottom:max(10px,var(--saB));
    left:max(10px,var(--saL));right:calc(52px + var(--saR));
    width:fit-content;max-width:calc(100% - 62px - var(--saL) - var(--saR));
    margin:0 auto;box-sizing:border-box;display:flex;align-items:baseline;gap:0.6em;
    z-index:1000;background:rgba(${aero ? '9,6,2' : '6,9,6'},0.93);border:1px solid rgba(${T.k},0.30);border-radius:20px;
    padding:6px 14px;font-size:13px;letter-spacing:1px;
    color:rgba(${T.x},0.90);white-space:nowrap;opacity:0;transition:opacity 0.4s;
    overflow:hidden;cursor:pointer;pointer-events:none;}
  /* ★ An invisible pill no longer swallows taps meant for the map beneath it. */
  #toast.on{opacity:1;pointer-events:auto;}
  .tf,.ta{flex:none;}
  .tg,.tx{flex:0 1 auto;min-width:0;overflow:hidden;text-overflow:ellipsis;}
  .tf{color:rgba(${T.x},1);font-size:14px;}
  .tg{color:rgba(${T.x},0.70);}
  .ta{color:rgba(${T.x},0.60);font-size:12px;}
  /* ★ iPhone SE with Display Zoom (320 pt) is the narrowest layout the app has to survive. */
  @media (max-width:400px){#toast{padding:5px 11px;letter-spacing:0.4px;gap:0.5em;}}
  /* ── legend — skin lsv-smap-legend / lsv-hfdl-legend ── */
  #legend{position:absolute;bottom:max(44px,calc(var(--saB) + 34px));left:max(10px,var(--saL));
    z-index:1000;font-size:12px;letter-spacing:0.8px;color:rgba(${T.x},0.80);pointer-events:auto;}
  #legbody{display:none;position:absolute;bottom:0;left:0;background:rgba(${aero ? '9,6,2' : '6,9,6'},0.92);
    border:1px solid rgba(${T.k},0.18);border-radius:8px;padding:7px 9px;white-space:nowrap;
    max-height:min(320px,calc(100vh - 200px));overflow-y:scroll;overflow-x:hidden;
    -webkit-overflow-scrolling:touch;overscroll-behavior:contain;touch-action:pan-y;}
  #legend.open #legbody{display:block;}
  #legbody::-webkit-scrollbar{width:4px;}
  #legbody::-webkit-scrollbar-track{background:transparent;}
  #legbody::-webkit-scrollbar-thumb{background:rgba(${T.k},0.40);border-radius:2px;}
  .lg-row{display:flex;align-items:center;gap:8px;margin:3px 0;font-size:12px;}
  /* ★ The mode letter on the LEAFLET FALLBACK spots map (no WebGL 2 / no GPU pack) — see drawLetters. As the web's .mkl. */
  .mkl{pointer-events:none}
  /* ★★ beta92 THE APRS SYMBOL on the digi map, its CALLSIGN under it from zoom 8 (body.aprsLb): white on a dark halo, so it
   *  reads on the dark map and the satellite imagery alike. Not a target — the symbol is. */
  .apk{position:relative;width:28px;height:28px}
  .apk svg{display:block}
  .apk .apl{display:none;position:absolute;top:29px;left:50%;transform:translateX(-50%);white-space:nowrap;pointer-events:none;
    font:bold 11px/1.15 ui-monospace,Menlo,monospace;letter-spacing:0.5px;color:#ffffff;padding:1px 3px;border-radius:3px;
    background:rgba(8,10,12,0.62);text-shadow:0 0 2px #000,0 1px 2px #000}
  body.aprsLb .apk .apl{display:block}
  .mkl b{display:block;width:12px;height:12px;font:bold 9px/12px ui-monospace,Menlo,monospace;text-align:center}
  .lg-dot{display:inline-block;width:12px;height:12px;border-radius:50%;flex-shrink:0;}
  .lg-mk{width:15px;height:15px;font:bold 9px/15px monospace;text-align:center;box-shadow:0 0 0 1.2px ${DIGI_MARKER_RIM};}
  .lg-sec{font-size:11px;letter-spacing:1.5px;color:rgba(${T.x},0.40);margin:6px 0 3px;}
  .scroll-arrow{display:none;position:sticky;left:0;right:0;text-align:center;font-size:13px;line-height:1;padding:2px 0;pointer-events:none;color:rgba(${T.x},0.90);}
  .scroll-arrow-up{top:0;}
  .scroll-arrow-dn{bottom:0;}
  .scroll-arrow.arr-on{display:block;}
  /* ── stats (digi/cw) — skin lsv-st ── */
  /* ★ Above the zoom stack, not on it: at 120 px the stats button sat over the GPU map's "+" (its
     control spans roughly 74-134 px from the bottom with the attribution beneath it). 2026-09-29. */
  #statsbtnwrap{position:absolute;bottom:max(146px,calc(var(--saB) + 136px));right:max(10px,var(--saR));
    z-index:1000;pointer-events:auto;}
  #statsbtn{display:flex;align-items:center;justify-content:center;width:28px;height:28px;
    background:rgba(6,9,6,0.88);border:1px solid rgba(${T.k},0.30);border-radius:8px;cursor:pointer;
    font-size:15px;line-height:1;-webkit-tap-highlight-color:transparent;touch-action:manipulation;color:rgba(${T.kt},0.80);}
  #statsbtn:active{background:rgba(${T.k},0.15);}
  /* ★ ONE RIGHT EDGE for the stats key and the zoom stack (Stuart, 2026-10-30: the stats key sat inboard of the zoom
     stack in landscape). The key keeps clear of the safe area (var(--saR) — the rounded corner and the
     island in landscape); the map's bottom-right controls only had their own 10 px margin. Both now sit max(10 px, inset)
     from the edge. */
  .maplibregl-ctrl-bottom-right,.leaflet-bottom.leaflet-right{right:max(0px,calc(var(--saR) - 10px));}
  #stsheet{display:none;position:absolute;inset:0;z-index:1500;background:rgba(4,12,4,0.82);
    color:rgba(${T.x},0.80);font-size:12px;letter-spacing:0.8px;
    backdrop-filter:blur(6px);-webkit-backdrop-filter:blur(6px);
    overflow-y:scroll;overflow-x:hidden;-webkit-overflow-scrolling:touch;overscroll-behavior:contain;touch-action:pan-y;
    padding:16px max(16px,var(--saR)) max(16px,var(--saB)) max(16px,var(--saL));
    scrollbar-width:thin;scrollbar-color:rgba(${T.k},0.50) rgba(${T.k},0.10);}
  #stsheet::-webkit-scrollbar{width:5px;}
  #stsheet::-webkit-scrollbar-track{background:rgba(${T.k},0.08);border-radius:3px;}
  #stsheet::-webkit-scrollbar-thumb{background:rgba(${T.k},0.50);border-radius:3px;min-height:40px;}
  #stsheet.open{display:block;}
  .st-close{position:sticky;top:0;float:right;background:rgba(${T.k},0.12);border:1px solid rgba(${T.k},0.35);
    border-radius:8px;color:rgba(${T.kt},0.85);font-family:inherit;font-size:13px;letter-spacing:1px;padding:5px 10px;
    cursor:pointer;-webkit-tap-highlight-color:transparent;touch-action:manipulation;margin-bottom:8px;z-index:10;}
  .st-title{font-size:15px;letter-spacing:2px;color:rgba(${T.x},0.70);margin-bottom:12px;padding-top:2px;}
  .st-grid{display:grid;grid-template-columns:1fr 1fr;gap:12px;max-width:700px;margin:0 auto;}
  @media(max-width:480px){.st-grid{grid-template-columns:1fr;}}
  .st-card{background:rgba(6,9,6,0.60);border:1px solid rgba(${T.k},0.12);border-radius:8px;padding:10px 12px;}
  .st-sect{font-size:11px;letter-spacing:1.5px;color:rgba(${T.x},0.45);margin:0 0 6px;}
  .st-row{display:flex;align-items:baseline;justify-content:space-between;gap:8px;margin:4px 0;font-size:13px;}
  .st-val{color:rgba(${T.x},0.95);font-size:14px;font-weight:bold;}
  .st-sub{font-size:11px;color:rgba(${T.x},0.45);letter-spacing:0.5px;margin:-2px 0 6px;}
  .st-bar{height:3px;background:rgba(${T.x},0.12);border-radius:2px;margin:2px 0 6px;}
  .st-bf{height:3px;background:rgba(${T.x},0.65);border-radius:2px;transition:width 0.4s;}
  ${isTrk ? TRACK_CARD_CSS : ''}
  ${kind === 'digi' ? `
  /* ★★★ beta92 / beta97 THE DIGI MODES MAP's KEY (the legend panel — src/utils/digiMapStats.ts writes it, the web's class names,
     styled here in the map's colours), opened from MAP CONTROLS → KEY. The STATS and SUMMARY panels went to the STATS card. */
  #legend.dgoff{display:none;}
  .dpan{position:absolute;z-index:1100;display:none;box-sizing:border-box;background:rgba(6,9,6,0.92);border:1px solid rgba(${T.k},0.30);
    border-radius:8px;color:rgba(${T.x},0.85);font-size:12px;letter-spacing:0.4px;overflow-y:auto;overflow-x:hidden;
    -webkit-overflow-scrolling:touch;overscroll-behavior:contain;touch-action:pan-y;
    scrollbar-width:thin;scrollbar-color:rgba(${T.k},0.50) transparent;}
  .dpan.on{display:block;}
  .dpan::-webkit-scrollbar{width:4px;}
  .dpan::-webkit-scrollbar-thumb{background:rgba(${T.k},0.45);border-radius:2px;}
  .dpan .sect{font-size:10px;letter-spacing:1.5px;color:rgba(${T.x},0.50);margin:10px 0 6px;border-top:1px solid rgba(${T.k},0.15);padding-top:8px;}
  .dpan .dc>.sect:first-child{border-top:none;margin-top:0;padding-top:0;}
  .dpan .row{display:flex;justify-content:space-between;gap:8px;margin:3px 0;font-size:12px;}
  .dpan .row b{color:rgba(${T.x},1);}
  .dpan .bar{height:3px;background:rgba(${T.x},0.12);border-radius:2px;margin:2px 0 5px;}
  .dpan .bar i{display:block;height:3px;border-radius:2px;background:rgba(${T.x},0.75);}
  .dpan .sub{font-size:10.5px;color:rgba(${T.x},0.50);margin:-2px 0 6px;}
  .dpan .rose{display:grid;grid-template-columns:repeat(4,1fr);gap:4px 8px;}
  .dpan .rose div{font-size:11px;}
  .dpan .rose .n{color:rgba(${T.x},0.50);}
  .dpan .lrow{display:flex;align-items:center;gap:7px;padding:2px 0;white-space:nowrap;font-size:12px;}
  .dpan .lrow .rx{display:inline-flex;width:12px;height:12px;}
  .dpan .lrow .lc{margin-left:auto;padding-left:10px;color:rgba(${T.x},0.50);}
  .dpan .lrow.foot{color:rgba(${T.x},0.50);font-size:10px;margin-top:4px;}
  .dpan .sw{width:11px;height:11px;border-radius:50%;flex:0 0 11px;}
  .dpan .sw.mk{width:15px;height:15px;flex:0 0 15px;box-shadow:0 0 0 1.2px ${DIGI_MARKER_RIM};font:bold 9px/15px monospace;text-align:center;}
  .dpan .asym{display:inline-flex;width:16px;height:16px;flex:0 0 16px;}
  .dpan .asym svg{width:16px;height:16px;}
  /* ★ the toast stands clear of the cards' LIST drawer (its footprint: __amListWH) */
  body.amL #toast{bottom:calc(var(--amH,0px) + 18px);}
  ` : ''}
  ${CARDS ? `
  /* ★★★ beta97 THE CARDS: the KEY is the MAP card's fold (React Native draws it from the page's own legend — mapLegend.ts);
     the page's legend panels never show here. The credits sit above the cards' bottom-right group. */
  #dleg,#legend{display:none!important;}
  .maplibregl-ctrl-bottom-right,.leaflet-bottom.leaflet-right{bottom:var(--cardsBrB,0px)!important;}
  ` : ''}
  /* ★★★ beta97 THE CREDITS ARE THE CARDS' (i) (Stuart, build 587: "the credits (i) is missing"): the native (i) in the
     bottom-right group asks for them (__credits); shown, they open in full just above that group, folded they are gone from
     the page entirely — no page (i) under the React Native layer. Open as the map opens, folded after 5 s / the first touch. */
  body:not(.credOn) .maplibregl-ctrl-attrib,body:not(.credOn) .leaflet-control-attribution{display:none!important;}
  .maplibregl-ctrl-attrib-button{display:none!important;}
  body.credOn .maplibregl-ctrl-attrib{display:block!important;min-height:0!important;padding:3px 8px!important;border-radius:8px!important;margin:0 8px 6px 0!important;}
  body.credOn .maplibregl-ctrl-attrib .maplibregl-ctrl-attrib-inner{display:block!important;}
  .maplibregl-ctrl-bottom-right .maplibregl-ctrl-attrib,.leaflet-bottom.leaflet-right .leaflet-control-attribution{max-width:calc(100vw - 24px);white-space:normal;}
  ${isTrk ? `
  /* ★★★ beta97 THE MAP CARDS (MapChrome, React Native over this page) own every corner: LIST bottom-left, ? · scale · [− +]
     bottom-right, the ✕ and RATE on top. */
  /* ★★★ beta97 the map credits' (i): just above the cards' bottom-right group (React Native says how high — __cardsBr) */
  .maplibregl-ctrl-bottom-right,.leaflet-bottom.leaflet-right{bottom:var(--cardsBrB,0px)!important;}
  /* ★★★ beta97 the KEY is the MAP card's fold (React Native) — the page's legend never opens on a card map */
  #legend{display:none!important;}
  /* ★★★ beta97 hotfix (Stuart, 11-28: a MeshCore node's card under the chips, its × unreachable) a map item's own card sits
     in the room React Native gives it (__cardsArea — itemCardArea): below the top corners, clear of both chip columns,
     above the LIST and the bottom-right group; its body scrolls and its × stays at the top, a full-size target */
  .vtl-card{top:var(--caT,10px)!important;right:var(--caR,10px)!important;bottom:auto!important;
    max-width:min(340px,calc(100% - var(--caR,10px) - var(--caL,10px)))!important;max-height:calc(100% - var(--caT,10px) - var(--caB,10px))!important;}
  .vtl-card .vtl-x{position:sticky!important;top:-10px;float:right;margin:-8px -10px 0 6px;min-width:40px;min-height:40px;font-size:20px!important;
    z-index:2;background:rgba(10,14,20,.94)!important;border-radius:8px;}
  /* ★★ THE ATTRIBUTION STAYS READABLE BESIDE THE LIST: its text is narrowed to the room right of the list (the list
     reports its width, __adsbListW; 0 as a pill) and wraps upwards instead of running underneath it. */
  .maplibregl-ctrl-bottom-right .maplibregl-ctrl-attrib,.leaflet-bottom.leaflet-right .leaflet-control-attribution{
    max-width:calc(100vw - var(--adsbListW,0px) - 40px - var(--saL) - var(--saR));white-space:normal;}` : ''}
body.amCardOk .amMsgLink{display:block !important;}
</style>
</head><body>
${/* ★★★ beta97 THE MAP CARDS: no map has a top bar or a filter row any more — the ✕, the count, SNAP / FIT and the filters
     are the cards' (React Native: MapChrome). */ ''}
<div id="map">
  <div id="lmap"></div>
 ${/* ★★ beta96 stage 6: ADS-B mode's screen is the AIR & SEA map — its capture and antenna warnings live there */ ''}
  <div id="legend"${kind === 'digi' ? ' class="dgoff"' : ''}>
    <div id="legbody">
      <div class="scroll-arrow scroll-arrow-up" id="arr-up">&#9650;</div>
      ${kind === 'airsea' ? airSeaLegend() : kind === 'aprs' ? `${legAprsHtml()}` : kind === 'avdata' ? `
${legAv}
      ` : kind === 'vormap' ? `
${legVor}
      ` : kind === 'sondes' ? `
${legSd}
      ` : kind === 'ism' ? `${legIsmHtml()}` : kind === 'navtex' || kind === 'ais' || kind === 'dsc' ? `
${legShip}
      ` : isHfdl ? `
      <div class="lg-sec">AIRCRAFT AGE</div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(80,255,120,0.92);"></span><span>&lt; 2 min</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(180,255,80,0.88);"></span><span>&lt; 5 min</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(255,190,40,0.85);"></span><span>&lt; 15 min</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(255,80,60,0.75);"></span><span>older</span></div>
      <div class="lg-sec">GND STATION</div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(60,220,80,0.92);"></span><span>strong</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(220,200,40,0.92);"></span><span>medium</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(255,100,60,0.85);"></span><span>weak</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(120,120,140,0.60);"></span><span>no sig</span></div>
      ` : kind === 'digi' ? `
      <div class="lg-sec">MODE</div>
      ${legendModes.map((m) => { const st = digiModeStyle(m); return `<div class="lg-row"><span class="lg-dot lg-mk" style="background:${st.colour};color:${st.ink};">${esc(st.letter)}</span><span>${esc(m)}</span></div>`; }).join('')}
      <div class="lg-row"><span>Colour + letter = mode</span></div>
      <div class="lg-sec">APRS (the APRS key)</div>
      ${APRS_LEGEND.map((r) => `<div class="lg-row"><span style="display:inline-flex;width:20px;height:20px">${aprsLegendIcon(r, 20).html}</span><span>${esc(r.words)}</span></div>`).join('')}
      <div class="lg-sec">SNR / SIZE</div>
      <div class="lg-row"><span class="lg-dot" style="width:14px;height:14px;background:rgba(255,255,255,0.5);box-shadow:0 0 6px 3px rgba(255,255,255,0.4);"></span><span>Strong (&ge;0 dB)</span></div>
      <div class="lg-row"><span class="lg-dot" style="width:9px;height:9px;background:rgba(255,255,255,0.5);"></span><span>Medium (-20 to 0)</span></div>
      <div class="lg-row"><span class="lg-dot" style="width:6px;height:6px;background:rgba(255,255,255,0.3);"></span><span>Weak (&lt; -20 dB)</span></div>
      ` : `
      <div class="lg-sec">BAND COLOUR</div>
      <div class="lg-row"><span class="lg-dot" style="background:#9b30d9;"></span><span>2200m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#c71585;"></span><span>630m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#e8001e;"></span><span>160m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ff5500;"></span><span>80m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ff8c00;"></span><span>60m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ffd700;"></span><span>40m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#aacc00;"></span><span>30m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#00cc44;"></span><span>20m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#00ccaa;"></span><span>17m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#00aaff;"></span><span>15m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#0055ff;"></span><span>12m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#6600ff;"></span><span>11m</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#cc00cc;"></span><span>10m</span></div>
      <div class="lg-sec">SNR / SIZE</div>
      <div class="lg-row"><span class="lg-dot" style="width:14px;height:14px;background:rgba(255,255,255,0.5);box-shadow:0 0 6px 3px rgba(255,255,255,0.4);"></span><span>Strong (&ge;0 dB)</span></div>
      <div class="lg-row"><span class="lg-dot" style="width:9px;height:9px;background:rgba(255,255,255,0.5);"></span><span>Medium (-20 to 0)</span></div>
      <div class="lg-row"><span class="lg-dot" style="width:6px;height:6px;background:rgba(255,255,255,0.3);"></span><span>Weak (&lt; -20 dB)</span></div>
      `}
      <div class="scroll-arrow scroll-arrow-dn" id="arr-dn">&#9660;</div>
    </div>
  </div>
  ${kind === 'digi' ? `
  <div class="dpan" id="dleg"><div class="dc"></div></div>` : ''}
  ${kind === 'cw' ? `
  <div id="statsbtnwrap"><div id="statsbtn" title="Stats">&#128202;</div></div>
  <div id="stsheet">
    <button class="st-close" id="stclose">&#10005; CLOSE</button>
    <div class="st-title">CW SPOTS &mdash; STATISTICS</div>
    <div class="st-grid">
      <div class="st-card">
        <div class="st-sect">RANGE</div>
        <div class="st-row"><span>Closest</span><span class="st-val" id="s-close">&mdash;</span></div>
        <div class="st-sub" id="s-close-sub"></div>
        <div class="st-row"><span>Furthest</span><span class="st-val" id="s-far">&mdash;</span></div>
        <div class="st-sub" id="s-far-sub"></div>
      </div>
      <div class="st-card">
        <div class="st-sect">TOP COUNTRIES</div>
        <div id="s-countries"></div>
      </div>
      <div class="st-card">
        <div class="st-sect">SPOTS BY BAND</div>
        <div id="s-bands"></div>
      </div>

    </div>
  </div>` : ''}
  <div id="toast"></div>
</div>
<script>
var BASE=${jsStringLiteral(base)}, WSBASE=${jsStringLiteral(wsBase)}, KIND=${jsStringLiteral(kind)}, UUID=${jsStringLiteral(uuid)};
/* ★★★ EVERY SERVER STRING THAT GOES INTO HTML GOES THROUGH esc(). Popups and the stats sheet are built as HTML;
 *  a callsign, flight or station name is text from someone else's server and must never become markup. */
function esc(v){return String(v==null?'':v).replace(/[&<>"']/g,function(c){return{'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c];});}
function numOr(v,d){var n=typeof v==='number'?v:parseFloat(v);return isFinite(n)?n:d;}
var LOCAL=${local ? 1 : 0};
var GL_OK=${gl ? 1 : 0};
var DETAIL_OK=${gl && opts?.detail ? 1 : 0};
var VM_STYLE=${gl ? JSON.stringify(VIBEMAP_STYLE) : 'null'};
var RX_LAT=${rxLat || 0}, RX_LON=${rxLon || 0};
var STORE_WIN=${storeWindows ? 'true' : 'false'};   // ★ beta90 the DIGI MODES MAP's server windows
// Maidenhead locator → square-centre lat/lon (on-device FT8 spots carry a grid,
// not lat/lon). 4- or 6-char; returns null if invalid.
function gridLL(g){
  if(!g)return null; g=String(g).trim().toUpperCase();
  if(!/^[A-R]{2}[0-9]{2}([A-X]{2})?$/.test(g))return null;
  if(g==='RR73')return null; // FT8's sign-off, not a square near the Pole (grid.ts gridToLatLon, same rule)
  var lon=(g.charCodeAt(0)-65)*20-180, lat=(g.charCodeAt(1)-65)*10-90;
  lon+=(g.charCodeAt(2)-48)*2; lat+=(g.charCodeAt(3)-48);
  if(g.length===6){lon+=(g.charCodeAt(4)-65)*(2/24)+(1/24);lat+=(g.charCodeAt(5)-65)*(1/24)+(0.5/24);}
  else{lon+=1;lat+=0.5;}
  return{lat:lat,lon:lon};
}
var CABBR=${JSON.stringify(CABBR)};
function abbr(c){if(!c)return'';var s=String(c).trim();if(CABBR[s])return CABBR[s];return s.length>10?s.substring(0,9)+'\\u2026':s;}
// preferCanvas: the SPOT layer is circleMarkers, one SVG node each, all repositioned on every
// pan frame — and unlike the browser this WebView is on the phone doing the viewing, which is
// the device least able to afford it. Canvas draws them into one element for the same picture.
// ★ It changes VECTOR layers only: the aircraft and ground-station divIcons stay DOM, which is
//   what they must be — they carry the CSS glide and pulse animations.
/* ★★★ THE SWITCH. With WebGL 2 and the map files on disk, the GPU map is created here and
 *  window.L becomes the adapter, so every L.marker / flyToBounds below lands on the GPU map. Anything
 *  else — no WebGL 2, files missing, an exception — leaves Leaflet exactly as it was. */
var GLVM=null;
function glLoad(path,kind){return new Promise(function(res){try{var x=new XMLHttpRequest();x.open('GET',path);
  x.responseType=kind==='text'?'text':'arraybuffer';
  x.onload=function(){res((x.status===0||x.status===200)&&x.response?x.response:null);};
  x.onerror=function(){res(null);};x.send();}catch(e){res(null);}});}
if(GL_OK&&window.VibeMapGL&&window.VibeMapGLCompat&&VM_STYLE){
  try{
    /* ★ The high-detail pack, when installed, is read by byte range over the bridge (mapglDetail.ts):
     *  the page asks, React Native answers with exactly those bytes, base64. */
    window.__mgWait={};window.__mgSeq=0;
    window.__mgDeliver=function(id,b64){var w=window.__mgWait[id];if(!w)return;delete window.__mgWait[id];
      if(!b64){w(null);return;}try{var bin=atob(b64),u=new Uint8Array(bin.length);for(var i=0;i<bin.length;i++)u[i]=bin.charCodeAt(i);w(u.buffer);}catch(e){w(null);}};
    /* ★★ b102 WITH THE BUNDLED PACKS' RETRIES (mapPackRead.ts): one try with a 10 s limit was all the detail pack had, and
     *  pmtiles KEEPS a failed header read (its SharedPromiseCache caches the rejection) — one slow answer on a busy bridge
     *  and the High Detail layers were gone for the life of the page, with the coarse ones already cut at z6/z7 for them. */
    var detailRead=DETAIL_OK&&window.ReactNativeWebView?(${PACK_READ_JS})(function(name,off,len,cb){
      var id='mg'+(++window.__mgSeq);window.__mgWait[id]=cb;
      window.ReactNativeWebView.postMessage(JSON.stringify({t:'mgrange',id:id,off:off,len:len}));
      setTimeout(function(){delete window.__mgWait[id];},120000);
    },{onRetry:function(n,k,why){console.warn('GPU map: detail read retried (try '+k+', '+why+')');}}):null;
    var detailRange=detailRead?function(off,len){return detailRead('vibemap-detail.pmtiles',off,len);}:null;
    /* ★★★ beta96 THE BUNDLED PACKS BY RANGE TOO (mapglPack.ts readPackRange): basic 18 MB + relief + runways used to sit
     *  in this page whole (~30 MB) while a map was open. Same bridge and deliverer as the detail pack. */
    /* ★★★ b96-satgrace (Mac Ha: ships and no land) each piece is ASKED AGAIN when it times out or comes back empty — a
     *  few tries, each waiting longer (a busy bridge is slow, not gone); a late answer to an earlier try still counts
     *  (its waiter is kept for two minutes). mapPackRead.ts has the whole story and the test. */
    var packRange=window.ReactNativeWebView?(${PACK_READ_JS})(function(name,off,len,cb){
      var id='mp'+(++window.__mgSeq);window.__mgWait[id]=cb;
      window.ReactNativeWebView.postMessage(JSON.stringify({t:'mgpack',id:id,f:name,off:off,len:len}));
      setTimeout(function(){delete window.__mgWait[id];},120000);
    },{onRetry:function(n,k,why){console.warn('GPU map: '+n+' read retried (try '+k+', '+why+')');}}):null;
    GLVM=VibeMapGL.createNow(document.getElementById('lmap'),{style:VM_STYLE,load:glLoad,base:'${glBase}',detailRange:detailRange,packRange:packRange,
      profile:((KIND==='hfdl'||KIND==='ndb'||KIND==='avdata'||KIND==='vormap'||KIND==='airsea')?'aero':(KIND==='navtex'||KIND==='ais'||KIND==='dsc')?'marine':'spots'),center:[0,30],zoom:1,
      /* ★★ V12 beta90 a scale bar on every map — NM under the km on the sea and air maps (vibemapgl.js createNow) */
      /* ★★★ beta97 the map cards: on the track maps the scale is React Native's (MapChrome, bottom-right) — none here */
      scale:false});   // ★★★ beta97 the scale is the cards' (React Native) on every map
    if(GLVM){window.L=VibeMapGLCompat.install(GLVM);window.__GL=true;
      // ★ Belt to the CSS braces above: no native selection or drag ever starts on this page.
      ['selectstart','dragstart'].forEach(function(t){document.addEventListener(t,function(e){e.preventDefault();},{capture:true});});
      /* ★★★ b96-satgrace NEVER A SILENT BLANK: the basemap could not start (the basic pack unreadable even after the
       *  retries) — the app is told, rebuilds the page on the Leaflet map and says why (MapOverlay glfail). */
      GLVM.ready.catch(function(e){console.error('GPU map: '+e);
        try{if(window.ReactNativeWebView)window.ReactNativeWebView.postMessage(JSON.stringify({t:'glfail',why:String(e&&e.message||e)}));}catch(e2){}});
      // ★ The greyline on EVERY map (Stuart): HFDL 2026-09-27 — how many aircraft fly in the dark — and the
      //   digital / CW spots 2026-09-28, where it is propagation information, as in the web client.
      GLVM.setNight(true);}
  }catch(e){console.error('GPU map unavailable: '+e);GLVM=null;}
}
var map=L.map('lmap',{zoomControl:false,attributionControl:true,fadeAnimation:true,zoomAnimation:true,markerZoomAnimation:true,preferCanvas:true})
  .setView([30,0],2);
/* ★★★ beta97 NO PAGE ZOOM CONTROL (Stuart, build 587: "the old zoom controls seem to be still behind the ? and the zoom
 *  keys") — every map here is a card map: the cards' [− +] (__cardsZoom) is the only zoom. Do not add L.control.zoom (on the
 *  GPU map the compat layer turns it into MapLibre's NavigationControl). */
/* ★★ THE MAC'S TRACKPAD PINCH (Stuart, 2026-11-02: "pinch to zoom not working on it … it appears to be a mac only
 *  issue", every map in the iPad app on a Mac; the +/- keys work). There a pinch reaches the web view as neither touches
 *  nor WebKit gesture events, so neither MapLibre nor vibemapgl's gesture handler ever saw it. The app catches the pinch
 *  natively (MapOverlay, Mac only) and drives these: the zoom at the start, then start-zoom + log2(scale) around the
 *  point under the fingers — the same rule vibemapgl uses for Safari's gesture events. GPU map or Leaflet alike. */
(function(){
  var z0=null;
  function lp(x,y){var e=document.getElementById('lmap'),r=e?e.getBoundingClientRect():{left:0,top:0};return [x-r.left,y-r.top];}
  window.__vsPinchStart=function(){var g=map._gl;z0=g?g.getZoom():map.getZoom();};
  window.__vsPinch=function(sc,x,y){
    if(z0==null||!(sc>0))return;var g=map._gl,p=lp(x,y),z=z0+Math.log2(sc);
    if(g){g.easeTo({zoom:z,around:g.unproject(p),duration:0});}
    else if(map.setZoomAround){map.setZoomAround(map.containerPointToLatLng(p),z,{animate:false});}
  };
  window.__vsPinchEnd=function(){z0=null;};
})();
/* ★★★ A TILE CACHE, BECAUSE THE FLYOVER IS WHAT MAKES THIS MAP DIFFERENT. Leaflet's keepBuffer
 *  holds a skirt around the CURRENT view and nothing else: zoom in and the world tiles are
 *  destroyed, zoom back out and they are fetched again over the network, which is the black you
 *  see. Every other map in this product is panned by a human and never notices. This one snaps
 *  to each new aircraft, so it crosses the same ground over and over.
 *  ★★★ Stuart, 2026-09-26: "it went from zoomed in to a zoomed out full world view and it went
 *  black and it shouldnt have as we already had the full world view previously" — and that is
 *  exactly right, we HAD fetched them.
 *  ★★ THIS IS WHAT WAS ASKED FOR ALL ALONG, AND THE CODE DID THE OPPOSITE. What was built was a
 *  PREFETCH: 21 tiles pulled from OpenStreetMap on every map open, guessing at what a flight
 *  might cross. It could not work — a flyTo arcs through zooms and positions no fixed warm-up
 *  predicts — and prefetching a free service is the one thing their usage policy forbids.
 *  CACHING WHAT WE ACTUALLY FETCHED IS THE OPPOSITE: it is explicitly fine, and it makes us a
 *  LIGHTER user of OSM, not a heavier one.
 *  ★ Held as object URLs rather than trusting the HTTP cache: this document is loaded from an
 *    HTML STRING (see the WebView's source={{html}}), and a WebView's cache for such a document
 *    is not something to build a feature on. */
/* ★★★ THE TILE CACHE IS GONE, AND SO IS THE SYNTAX ERROR IT WAS HIDING. ~150 lines of LRU cache
 *  and a CachedTileLayer were built on 2026-09-26 to stop OSM tiles going black during the HFDL
 *  flyover, then made irrelevant the same afternoon when the basemap became bundled VECTORS —
 *  nothing to fetch means nothing to cache. It was never instantiated after that, and a
 *  DUPLICATED "return img; } });" sat at the end of it: a bare "return" at top level, which is a
 *  SyntaxError that kills the ENTIRE inline page script — basemap, markers and every handler.
 *  ★★ It never shipped (no APK was built that day), but it had been COMMITTED, and it survived
 *  because nothing parses this page at build time: the literal is just a string to TypeScript.
 *  ★ Dead code is not free. This is the second time today a fault hid inside something nobody
 *  was reading any more. The page's JS is now parse-checked — see the note on VIBEMAP_JS. */
/* ===== THE BASEMAP IS THE SHARED RENDERER =============================================
 * ★★★ ONE RENDERER, THREE READERS. This file used to carry its own crude copy: three tiers of
 *  country rings, a place dot and an airport glyph, and nothing else. Every improvement — relief
 *  tiles, landcover, the label ladder and its collision placer, world wrapping, the profiles —
 *  was paid for on the directory page and none of it reached the app. web/mapkit/vibemap.js is
 *  now the only copy; this page LOADS it. ✗ Do not re-implement a basemap here.
 * ★★ AND IT FIXES TWO FAULTS THE OLD COPY HAD: its tier-2 list asked for tier2-lakes.json and
 *  tier2-admin1.json, which are SHARDED on disk (tier2-lakes.s0.json …) and so 404'd every time;
 *  and MAP_DATA_BASE was referenced before it was assigned for half a day, throwing a
 *  ReferenceError into a catch, so the map drew nothing and said nothing. The shared renderer
 *  reads the "sharded" map in index.json, and it logs every draw failure.
 *  ★ No backtick may appear anywhere in this page, comments included: it would close the template
 *  literal, and the build error points at an unrelated line. That just cost another go.
 * ★★ PROFILES ARE SUBTRACTIONS. A profile decides which FEATURES earn screen space, never the
 *  palette: HFDL is aircraft, so airfields and runways matter and sea ports are noise; the spot
 *  maps ask WHERE someone is, so towns and the locator grid matter and airfields are noise.
 * ✗ STALE COMMENT, CORRECTED 2026-09-27: dataBase is RELATIVE ('mapdata/v1/'), not root-relative.
 *   This line went on claiming the opposite after the value changed, and the fetch shim's MARK —
 *   the one place that has to agree with it — was left matching the old spelling. That cost three
 *   builds of blue sea. Whatever this says, the shim now matches WITHOUT a leading slash so both
 *   spellings work; keep it that way rather than re-tightening it.
 * ★ (Historical) dataBase was ROOT-RELATIVE — the document is loaded from the instance origin, so it
 *  reaches the VibeServer the user is actually listening to, including a local dongle (a loopback
 *  VibeServer) and a Pi in hotspot mode with no uplink.
 * ★★★ AND WHEN THE INSTANCE IS NOT A VIBESERVER, THE APP ANSWERS INSTEAD. An UberSDR serves
 *  /addon/hfdl/aircraft and does NOT serve /mapdata/v1/ (200 vs 404), so the HFDL map used to draw
 *  aircraft over a void. Our own vector maps exist precisely so the app stops depending on anyone
 *  else for a basemap — openstreetmap.org blocked us for hammering their tiles — so the APP is the
 *  map source for every engine it drives: UberSDR, KiwiSDR, a local dongle. OWRX is the one that
 *  uses its own maps.
 * ★★ THE SHIM IS AT fetch(), NOT IN THE RENDERER. vibemap.js reaches for its data in four different
 *  places (the index probe, fetchJson, the shards, tier0-countrylabels); wrapping fetch catches all
 *  of them and needs no renderer change, which keeps ONE renderer. ✗ Do not add an app-only data
 *  path inside vibemap.js.
 * ★★ NETWORK FIRST, AND THAT IS DELIBERATE: a VibeServer may hold the FULL pack (tier2 shards, the
 *  relief rasters) and the embedded tier0/tier1 is the FLOOR, not a replacement. One failed
 *  index.json latches localOnly, so a non-VibeServer costs exactly ONE 404 and never one per layer.
 * ★ The bytes come over the bridge from RN (see onMessage/__mdDeliver): the data cannot live in this
 *  page, because the page is a string and 14 MB of it would be built on every open. */
/* ★★★ THE INSTANCE IS FETCHED BY REACT NATIVE, NOT BY THIS PAGE — AND THAT IS THE WHOLE POINT.
 *  The page used to be given the INSTANCE as its origin so /addon/hfdl/* was same-origin (most
 *  UberSDRs have CORS off). That forced the MAP DATA over the RN bridge instead, which is exactly
 *  backwards: ~15 MB of static map on the slow path, a few KB of aircraft every 5 s on the fast
 *  one. Stuart: "that is what I want — maps stored on device so animations are smooth."
 *  ★★ So the page now loads from a LOCAL origin with the map pack beside it on disk, and the only
 *     thing crossing the bridge is the small, frequent aircraft feed. RN's fetch is not bound by
 *     browser CORS, so an instance with CORS off still works — the very reason the instance origin
 *     was chosen in the first place, now served better by not using it.
 *  ★ Returns parsed JSON or null; every caller already treats a failure as "no data this tick". */
window.__hfWait = {};
window.__hfSeq = 0;
window.__hfDeliver = function(id, body){
  var w = window.__hfWait[id];
  if(w){ delete window.__hfWait[id]; w(body); }
};
function hostFetch(path){
  return new Promise(function(res){
    if(!window.ReactNativeWebView){ res(null); return; }
    var id = 'hf' + (++window.__hfSeq);
    window.__hfWait[id] = res;
    window.ReactNativeWebView.postMessage(JSON.stringify({ t:'hostfetch', id:id, path:path }));
    /* ★ Never wait for ever: a lost reply must read as "nothing this tick", which every caller
     *  already handles, rather than stalling the poll loop that feeds the animation. */
    setTimeout(function(){ if(window.__hfWait[id]){ delete window.__hfWait[id]; res(null); } }, 12000);
  });
}
window.__mdWait = {};
window.__mdSeq = 0;
window.__mdDeliver = function(id, body){
  var w = window.__mdWait[id];
  if(w){ delete window.__mdWait[id]; w(body); }
};
/* ★★★ BIG FILES ARRIVE IN PIECES, BECAUSE ONE INJECTION CANNOT CARRY THEM.
 *  Three builds showed the same pattern and I kept reading it as a permissions problem: the small
 *  label files arrived and every megabyte layer — tier0-cover, tier1-cover, the coastlines — did
 *  not, so the map drew sea, continent labels and nothing else. Stuart saw it three times: "no
 *  map, just sea", "I see labels for continents".
 *  ★★ SIZE WAS THE ONLY VARIABLE THAT EVER CORRELATED. injectJavaScript hands WKWebView a script
 *     SOURCE STRING, and a 2.2 MB one does not survive the trip. Splitting it needs no permission
 *     from anybody, which is the point: it removes the guess rather than making a better one.
 *  ★ Reassembled in order and only resolved when every part is in, so a short delivery fails as
 *    "no data" — the renderer's own coarse-map path — rather than as half a continent. */
window.__mdParts = {};
window.__mdChunk = function(id, i, n, part){
  var b = window.__mdParts[id] || (window.__mdParts[id] = { n: n, got: 0, buf: [] });
  b.buf[i] = part; b.got++;
  if (b.got >= b.n) {
    delete window.__mdParts[id];
    var w = window.__mdWait[id];
    if (!w) return;
    delete window.__mdWait[id];
    /* ✗✗✗ THE JOINED TEXT IS STILL JSON-ENCODED, AND I SHIPPED IT RAW IN 340.
     *     The direct path interpolates the payload as a JavaScript STRING LITERAL, so the page
     *     is handed the DECODED text. The chunked path slices that same encoded form, outer
     *     quotes and all — so joining the pieces reproduces the ENCODED text, not the string.
     *     Every chunked layer arrived still wearing its backslash-escaped quotes, and parsed as
     *     nothing.
     *  ★ One decode here puts the two paths back on the same contract. Splitting the ESCAPED
     *    text is still right (a boundary cannot then cut a multi-byte character in half) — it
     *    just has to be UNescaped once it is whole again. */
    var out = null;
    try { out = JSON.parse(b.buf.join('')); } catch (e) { out = null; }
    w(out);
  }
};
(function(){
  var localOnly = false;
  var real = window.fetch.bind(window);
  /* ✗✗✗ THE MARK HAD A LEADING SLASH AND dataBase DID NOT, SO THE SHIM NEVER FIRED.
   *     dataBase is 'mapdata/v1/' — I made it relative earlier today to fix a different symptom
   *     — and this tested indexOf('/mapdata/v1/'). A request for 'mapdata/v1/tier0-cover.json'
   *     does not contain that string, so indexOf returned -1, the shim handed it to the REAL
   *     fetch, it resolved against file://.../vibemap.html, found nothing, and failed. No
   *     exception, no console output, no land: Stuart attached Safari's inspector to the page and
   *     the console was COMPLETELY EMPTY, which is what finally pinned it.
   *  ★★ AN EMPTY CONSOLE WAS THE FINDING, not a dead end. The page was not crashing, it was
   *     running perfectly and being handed nothing — and every layer fails to a quiet null by
   *     design, so silence is exactly what a delivery miss looks like from inside the page.
   *  ★★ ONE RULE, TWO READERS, and I wrote both halves. The comment on dataBase three hundred
   *     lines down STILL said "root-relative on purpose" after I made it relative. When a value
   *     and the thing that matches it live apart, changing one is changing half.
   *  ★ Matching without the leading slash accepts both spellings, so neither a relative nor a
   *    root-relative dataBase can break it again. */
  var MARK = 'mapdata/v1/';
  function ask(file){
    return new Promise(function(res){
      if(!window.ReactNativeWebView){ res(null); return; }
      var id = 'md' + (++window.__mdSeq);
      window.__mdWait[id] = res;
      window.ReactNativeWebView.postMessage(JSON.stringify({ t:'mapdata', id:id, file:file }));
      // ★ Never leave the renderer awaiting forever: a lost message must read as "no data",
      //   which it already handles (it draws the coarser map), not as a hung basemap.
      setTimeout(function(){ if(window.__mdWait[id]){ delete window.__mdWait[id]; res(null); } }, 10000);
    });
  }
  function reply(body){
    if(body == null) return new Response('', { status: 404 });
    return new Response(body, { status: 200, headers: { 'Content-Type': 'application/json' } });
  }
  window.fetch = function(u, opt){
    var s = (typeof u === 'string') ? u : ((u && u.url) || '');
    var i = s.indexOf(MARK);
    if(i < 0) return real(u, opt);
    var file = s.slice(i + MARK.length);
    if(localOnly) return ask(file).then(reply);
    var miss = function(){
      if(file.indexOf('index.json') === 0) localOnly = true;
      return ask(file).then(reply);
    };
    /* ★★★ READ IT OFF THE DISK — AND A file:// READ SUCCEEDS WITH STATUS 0, NOT 200.
     *  This raced fetch() against a 2.5 s timer and accepted the answer only if 'r.ok'. A local
     *  file is never 'ok': it has no HTTP status, so it reports 0. MEASURED in WKWebView with this
     *  WebView's exact file-access settings (2026-09-27, the same WebKit as iOS): fetch() of the
     *  2.2 MB tier1-cover returned ALL 2,263,506 bytes in 54 ms — with ok:false. So every
     *  successful disk read was thrown away and the layer went over the React Native bridge
     *  instead, a JSON-encoded, chunked, injectJavaScript round trip. Worse, the first file to be
     *  "refused" was index.json, which latched localOnly: from then on EVERY file skipped the
     *  disk entirely. That is the sluggish, streaming map Stuart described ("it appears that we
     *  cannot read from super fast SSD storage that quickly") — the SSD was never asked.
     *  ✗ The old note here said a file:// fetch "can simply never settle". Measured, it settles;
     *    it was being rejected, not hung.
     *  ★★ XMLHttpRequest, not fetch: same file, 5 ms against 54 ms. A body with status 0 or 200
     *     is success; anything else, or no answer inside the guard, falls to the bridge. */
    return new Promise(function(resolve){
      var done = false;
      var finish = function(body){
        if(done) return; done = true; clearTimeout(t);
        resolve(body != null ? reply(body) : miss());
      };
      var t = setTimeout(function(){ finish(null); }, 2500);
      try {
        var x = new XMLHttpRequest();
        x.open('GET', s);
        x.onload = function(){
          var ok = (x.status === 0 || x.status === 200) && x.responseText && x.responseText.length > 0;
          finish(ok ? x.responseText : null);
        };
        x.onerror = function(){ finish(null); };
        x.send();
      } catch(e){ finish(null); }
    });
  };
})();
var VM = window.__GL ? null : VibeMap.attach(map, {
  /* ★★★ RELATIVE, NOT ROOT-RELATIVE, AND THE SLASH IS THE WHOLE DIFFERENCE. The page now lives on
   *  disk at <documents>/vibemap.html with the pack unpacked to <documents>/mapdata/v1/, so
   *  'mapdata/v1/x.json' resolves to the file beside it. A LEADING slash on a file:// document
   *  resolves to the FILESYSTEM ROOT — /mapdata/v1/... — which exists nowhere and fails silently,
   *  one layer at a time, exactly the quiet blank this rework exists to end. */
  dataBase: 'mapdata/v1/',
  profile: (KIND === 'hfdl' || KIND === 'ndb' || KIND === 'avdata' || KIND === 'vormap' || KIND === 'airsea') ? 'aero'
    // ★ sea maps show PORTS, not airports (Stuart, 2026-11-01: "we need the ports instead, so felixstowe dover etc")
    : (KIND === 'navtex' || KIND === 'ais' || KIND === 'dsc') ? 'marine' : 'spots',
  // ★★ V12 beta90 the scale bar (vibemap.js attach) — NM under the km on the sea and air maps
  scale: false,   // ★★★ beta97 the scale is the cards' (React Native) on every map — as the GPU map's (scale:false)
  /* ★ beta91 (Stuart 11-22: "map scale is behind the aircraft list box") the bottom-left corner is the live list's
   *  (AdsbLiveList / NdbLiveList / TrackLiveList, React Native over this page): there the scale sits bottom-right with the
   *  zoom keys */
  scalePosition: '${isTrk ? 'bottom-right' : 'bottom-left'}'
});
/* ★★★ THE STARTUP TILE WARM-UP IS GONE. It fetched 21 tiles from OpenStreetMap on every
 *  map open to hide the black gaps during a flyTo — and it did not hide them, because the arc
 *  passes through zooms and positions no fixed warm-up can anticipate. What it did do was make
 *  us look like an app bulk-fetching a free service, which their policy forbids and which got
 *  our tiles refused. The gaps are now invisible because #lmap is the basemap's own colour.
 *  ✗ Do not reintroduce prefetching against somebody else's tile server. */
var cnt={textContent:''};   // ★★★ beta97 no bar: the count is the LIST chip's (a holder the old code still writes)
/* ★★★ beta97 THE CARDS' BRIDGE, ONE FOR EVERY MAP OFF THE TRACK HOST (HFDL, spots, CW, the AMATEUR map): each kind sets
 *  window.__mapAuto ({state, toggle, fit}), window.__pageFocus(key) and tells React Native its rows (pageRowsTell). */
function rnPost(o){if(window.ReactNativeWebView)window.ReactNativeWebView.postMessage(JSON.stringify(o));}
${LEGEND_READ_JS}
/* ★★★ beta97 THE CREDITS ARE THE CARDS' (i) (Stuart, build 587): shown as the map opens, folded after 5 s or at the first
 *  touch; React Native's (i) in the bottom-right group toggles them (__credits) and is told the state ({t:'credits'}); a tap on
 *  the shown credits (not a link) folds them again. */
(function(){var on=false,done=false;
  function set(v){on=!!v;try{document.body.classList.toggle('credOn',on);}catch(e){}rnPost({t:'credits',on:on});}
  window.__credits=function(v){done=true;set(v==null?!on:!!v);};
  function fold(){if(done)return;done=true;set(false);}
  set(true);
  setTimeout(fold,5000);document.addEventListener('touchstart',fold,{once:true,passive:true});document.addEventListener('mousedown',fold,{once:true});
  document.addEventListener('click',function(e){var t=e.target;if(!t||!t.closest)return;
    if(t.closest('.maplibregl-ctrl-attrib,.leaflet-control-attribution')&&!t.closest('a'))set(false);},true);})();
var pageRowsSig='',pageRowsT=null,pageRowsFn=null,pageRowsN=0;   // ★ beta98-2 pageRowsN: how many the list's rows were cut from
function pageRowsTell(fn){pageRowsFn=fn;if(pageRowsT)return;pageRowsT=setTimeout(function(){pageRowsT=null;try{var rows=pageRowsFn?pageRowsFn():[];
  var sig=JSON.stringify(rows);if(sig!==pageRowsSig){pageRowsSig=sig;if(window.ReactNativeWebView)window.ReactNativeWebView.postMessage('{"t":"pageRows","n":'+(pageRowsN|0)+',"rows":'+sig+'}');}}catch(e){}},700);}
var toast=document.getElementById('toast');


// Legend toggle + scroll arrows (skin lsvScrollArrows)
var legEl=document.getElementById('legend'), legBody=document.getElementById('legbody');
function updArrows(el,upId,dnId){
  var atTop=el.scrollTop<4, atBot=el.scrollTop+el.clientHeight>=el.scrollHeight-4;
  var u=document.getElementById(upId), d=document.getElementById(dnId);
  if(u)u.classList.toggle('arr-on',!atTop);
  if(d)d.classList.toggle('arr-on',!atBot);
}
legBody.addEventListener('scroll',function(){updArrows(legBody,'arr-up','arr-dn');},{passive:true});
legBody.addEventListener('touchstart',function(e){e.stopPropagation();},{passive:true});
legBody.addEventListener('touchmove',function(e){e.stopPropagation();},{passive:true});


// Marker glide must not fight Leaflet's zoom repositioning
/* ★★★ PAST THIS MANY AIRCRAFT, STOP PRETENDING TO ANIMATE. A 2.2 s transition on 600 markers
 *  is not a smooth glide, it is a queue — and the queue is what makes the whole map feel broken.
 *  Below the threshold the animation is the thing Stuart wants ("that animation when it works is
 *  awesome"); above it, honest jumps beat a stutter.
 *  ★ Re-evaluated on every update, so a receiver that quietens down starts gliding again. */
/* ★ MOVES per poll, not markers on screen. 220 aircraft all moving at once (ADS-B) is a
 *  queue; 220 of 600 sitting still (HFDL) costs nothing to glide. */
var AC_GLIDE_MAX = 220;
window.__acGlideCheck = function(n){
  document.body.classList.toggle('nogmany', n > AC_GLIDE_MAX);
};
map.on('zoomstart',function(){document.body.classList.add('nog');});
map.on('zoomend',function(){setTimeout(function(){document.body.classList.remove('nog');},60);});
// Orientation change → relayout
window.addEventListener('resize',function(){setTimeout(function(){try{map.invalidateSize();}catch(e){}},120);});

${FMT_SPOT_TIME_JS}
function age(ms){var s=Math.floor((Date.now()-ms)/1000);if(s<5)return'just now';if(s<60)return s+'s ago';var m=Math.floor(s/60);return m<60?m+'m ago':Math.floor(m/60)+'h ago';}
function distKm(lat,lon){if(!RX_LAT&&!RX_LON)return null;var R=6371,r=Math.PI/180;var dLat=(lat-RX_LAT)*r,dLon=(lon-RX_LON)*r;var a=Math.sin(dLat/2)*Math.sin(dLat/2)+Math.cos(RX_LAT*r)*Math.cos(lat*r)*Math.sin(dLon/2)*Math.sin(dLon/2);return Math.round(R*2*Math.atan2(Math.sqrt(a),Math.sqrt(1-a)));}

var RX_SVG='<svg xmlns="http://www.w3.org/2000/svg" width="22" height="22" viewBox="0 0 22 22"><polygon points="11,1 21,10 17,10 17,21 13,21 13,15 9,15 9,21 5,21 5,10 1,10" fill="rgba(255,200,60,0.85)" stroke="rgba(0,0,0,0.5)" stroke-width="1"/></svg>';
function addRx(){if(RX_LAT||RX_LON){L.marker([RX_LAT,RX_LON],{icon:L.divIcon({html:RX_SVG,className:'',iconSize:[22,22],iconAnchor:[11,22]}),zIndexOffset:1000}).addTo(map).bindPopup('<div style="font-size:13px;letter-spacing:1px;">&#127968; Your receiver</div>');map.setView([RX_LAT,RX_LON],KIND==='hfdl'?4:3);}}

// Local/Kiwi (on-device decoder): RX position is injected (no /api/description). 0,0 = Null Island = unknown →
// ★★★ beta97 MAP CONTROLS offers SET MY LOCATION (React Native asks for a city) — the page draws no button of its own.
if(LOCAL){
  if(RX_LAT||RX_LON)addRx();
}else if(KIND==='ais'||KIND==='aprs'||KIND==='dsc'||KIND==='ism'||KIND==='navtex'||KIND==='sondes'||KIND==='avdata'||KIND==='vormap'||KIND==='airsea'){
  /* ★ V12 AIS / APRS: the server's /location, injected; the track layer draws the receiver's house itself (setReceiver). */
  if(RX_LAT||RX_LON)map.setView([RX_LAT,RX_LON],8);
}else{
  hostFetch('/api/description').then(function(d){ if(!d) throw 0; return d; }).then(function(d){
    var gps=d&&d.receiver&&d.receiver.gps;
    if(gps&&(gps.lat||gps.lon)){RX_LAT=gps.lat;RX_LON=gps.lon;}
    addRx();
  }).catch(function(){});
}

// ════════ HFDL (skin lsv-hfdl parity) ════════
if(KIND==='hfdl'){
  var gsM={}, acM={}, gsNames={};
  var glowGS=null, glowAC=null, lastFlight=null, pendingFit=null;
  var ageTimer=null;
  var snapOn=(function(){try{var v=localStorage.getItem('lsv_hfdl_snap');return v===null?true:v==='1';}catch(e){return true;}})();
  /* ★★★ beta97 SNAP (follow the latest flight) is the MAP card's AUTO; FIT frames every aircraft placed */
  window.__mapAuto={state:function(){return {on:snapOn,paused:false};},
    toggle:function(){snapOn=!snapOn;try{localStorage.setItem('lsv_hfdl_snap',snapOn?'1':'0');}catch(e){}},
    fit:function(){var ll=Object.keys(acM).map(function(k){return acM[k].getLatLng();});if(RX_LAT||RX_LON)ll.push(L.latLng(RX_LAT,RX_LON));
      if(ll.length)map.fitBounds(L.latLngBounds(ll),{padding:[40,40],maxZoom:7});}};
  window.__pageFocus=function(k){k=String(k||'');var m=acM[k];if(!m)return;map.setView(m.getLatLng(),Math.max(map.getZoom(),5));try{m.openPopup();}catch(e){}};

  /* ★★ ONE COLOUR PER MARKER, glowing or not — the pulse no longer swaps in yellow (see .pglow).
   *  Tones return the rgb triple separately so the pulse and ring can use it at their own alpha. */
  function acTone(lastSeen){var a=Math.floor(Date.now()/1000)-lastSeen;
    if(a<120)return{rgb:'80,255,120',a:0.92};if(a<300)return{rgb:'180,255,80',a:0.88};
    if(a<900)return{rgb:'255,190,40',a:0.85};return{rgb:'255,80,60',a:0.75};}
  function acColour(lastSeen){var t=acTone(lastSeen);return'rgba('+t.rgb+','+t.a+')';}
  function gsTone(sig){
    if(sig==null||sig===0)return{rgb:'120,120,140',a:0.60,x:true};
    if(sig>-40)return{rgb:'60,220,80',a:0.92};
    if(sig>-55)return{rgb:'220,200,40',a:0.92};
    return{rgb:'255,100,60',a:0.85};
  }
  /* ★ Start (rgb) or stop (null) a marker's pulse in its own colour. The custom property sits on the
   *  same element as the class, because that is the element the animation runs on. */
  function setPulse(mk,cls,rgb){
    try{
      if(mk.setPulse){mk.setPulse(rgb);return;}   // ★ a GPU marker draws its own (vibemapgl-compat.js)
      var el=mk.getElement();if(!el)return;
      var old=el.querySelector('.pglow');if(old)old.remove();
      if(rgb){
        el.style.setProperty('--pc',rgb);el.classList.add(cls);
        // ★ The glow layer: a copy of the icon, glowing, behind it — see .pglow (only its opacity animates).
        var svg=el.querySelector('svg');
        if(svg){var g=document.createElement('div');g.className='pglow';g.appendChild(svg.cloneNode(true));el.insertBefore(g,el.firstChild);}
      }
      else{el.classList.remove(cls);el.style.removeProperty('--pc');}
    }catch(e){console.error('HFDL: could not set the marker pulse',e);}
  }

  // skin _acSVG: fuselage ellipse + swept wings + tail, rotated, glow shadow
  function acSVG(glow,bearing,lastSeen){
    var t=acTone(lastSeen||0), c='rgba('+t.rgb+','+t.a+')';
    var f=glow?'filter:drop-shadow(0 0 5px rgba('+t.rgb+',0.85));':'';
    return'<svg xmlns="http://www.w3.org/2000/svg" width="26" height="26" viewBox="0 0 26 26" style="'+f+'">'
    +'<g transform="rotate('+numOr(bearing,0)+',13,13)">'
    +'<ellipse cx="13" cy="13" rx="2.5" ry="9" fill="'+c+'" stroke="rgba(0,0,0,0.3)" stroke-width="0.5"/>'
    +'<polygon points="13,10 24,17 24,19 13,15 2,19 2,17" fill="'+c+'" stroke="rgba(0,0,0,0.3)" stroke-width="0.5"/>'
    +'<polygon points="13,20 17,24 17,25 13,23 9,25 9,24" fill="'+c+'" stroke="rgba(0,0,0,0.3)" stroke-width="0.5"/>'
    +'</g></svg>';
  }

  // skin _gsSVG verbatim: lattice radio tower (mast + legs + cross braces +
  // ground line) with radiating wave arcs off the antenna tip, ✕ when silent
  function gsSVG(glow,sig){
    /* ★★ The signal-strength colour WHILE it glows too — it used to be yellow until the glow moved
     *  on. The same thresholds as sigBars and the legend. */
    var t=gsTone(sig), c='rgba('+t.rgb+','+t.a+')', xOver=!!t.x;
    var f=glow?'filter:drop-shadow(0 0 5px rgba('+t.rgb+',0.85));':'';
    var svg='<svg xmlns="http://www.w3.org/2000/svg" width="30" height="36" viewBox="0 0 30 36" style="'+f+'">'
    +'<path d="M10,11 A7,7 0 0,0 10,1" fill="none" stroke="'+c+'" stroke-width="2" stroke-linecap="round"/>'
    +'<path d="M20,11 A7,7 0 0,1 20,1" fill="none" stroke="'+c+'" stroke-width="2" stroke-linecap="round"/>'
    +'<path d="M7,14 A11,11 0 0,0 7,-2" fill="none" stroke="'+c+'" stroke-width="1.3" stroke-linecap="round" opacity="0.55"/>'
    +'<path d="M23,14 A11,11 0 0,1 23,-2" fill="none" stroke="'+c+'" stroke-width="1.3" stroke-linecap="round" opacity="0.55"/>'
    +'<circle cx="15" cy="6" r="2.8" fill="'+c+'"/>'
    +'<line x1="15" y1="6" x2="15" y2="30" stroke="'+c+'" stroke-width="1.8" stroke-linecap="round"/>'
    +'<line x1="15" y1="8" x2="4" y2="30" stroke="'+c+'" stroke-width="1.8" stroke-linecap="round"/>'
    +'<line x1="15" y1="8" x2="26" y2="30" stroke="'+c+'" stroke-width="1.8" stroke-linecap="round"/>'
    +'<line x1="8" y1="19" x2="22" y2="19" stroke="'+c+'" stroke-width="1.4" stroke-linecap="round"/>'
    +'<line x1="5" y1="26" x2="25" y2="26" stroke="'+c+'" stroke-width="1.4" stroke-linecap="round"/>'
    +'<line x1="8" y1="19" x2="15" y2="26" stroke="'+c+'" stroke-width="1" stroke-linecap="round" opacity="0.7"/>'
    +'<line x1="22" y1="19" x2="15" y2="26" stroke="'+c+'" stroke-width="1" stroke-linecap="round" opacity="0.7"/>'
    +'<line x1="5" y1="26" x2="15" y2="30" stroke="'+c+'" stroke-width="1" stroke-linecap="round" opacity="0.7"/>'
    +'<line x1="25" y1="26" x2="15" y2="30" stroke="'+c+'" stroke-width="1" stroke-linecap="round" opacity="0.7"/>'
    +'<line x1="1" y1="30" x2="29" y2="30" stroke="'+c+'" stroke-width="2.2" stroke-linecap="round"/>'
    +'<line x1="4" y1="30" x2="2" y2="34" stroke="'+c+'" stroke-width="1.8" stroke-linecap="round"/>'
    +'<line x1="26" y1="30" x2="28" y2="34" stroke="'+c+'" stroke-width="1.8" stroke-linecap="round"/>';
    if(xOver){
      svg+='<circle cx="24" cy="30" r="6" fill="rgba(9,6,2,0.90)" stroke="rgba(200,40,40,0.90)" stroke-width="1.2"/>'
      +'<line x1="20.5" y1="26.5" x2="27.5" y2="33.5" stroke="rgba(220,50,50,0.95)" stroke-width="1.8" stroke-linecap="round"/>'
      +'<line x1="27.5" y1="26.5" x2="20.5" y2="33.5" stroke="rgba(220,50,50,0.95)" stroke-width="1.8" stroke-linecap="round"/>';
    }
    return svg+'</svg>';
  }
  function icon(svg,w,h,ax,ay){return L.divIcon({html:svg,className:'glide',iconSize:[w,h],iconAnchor:[ax,ay],popupAnchor:[0,-ay]});}
  /* ★★★ ON THE GPU MAP THE AIRCRAFT AND STATIONS ARE GPU SYMBOLS, NOT ELEMENTS (2026-10-13). As DOM markers MapLibre
   *  moved every one of them on every frame of a pan or a fly — 9 fps flying over WESSEX's ~650 aircraft on a
   *  Moto G35, 35 with them hidden. L.gpuMarker (vibemapgl-compat.js) draws them all in one GPU pass. Its icons are
   *  drawn UN-rotated with the heading as a property (4 colours = 4 images, not one per 3°), and the glow is baked
   *  into the image instead of a CSS filter. The Leaflet fallback keeps its DOM icons exactly as before. */
  var GPU=!!(window.__GL&&L.gpuMarker);
  function acIcon(glow,hdg,ls){
    if(GPU)return{svg:acSVG(false,0,ls),w:26,h:26,ax:13,ay:13,rot:hdg||0,glow:glow?acTone(ls||0).rgb:null};
    return icon(acSVG(glow,hdg,ls),26,26,13,13);
  }
  function gsIcon(glow,sig){
    if(GPU)return{svg:gsSVG(false,sig),w:30,h:36,ax:15,ay:36,rot:0,glow:glow?gsTone(sig).rgb:null};
    return icon(gsSVG(glow,sig),30,36,15,36);
  }
  function newMarker(ll,ic,o){return GPU?L.gpuMarker(ll,ic,o):L.marker(ll,Object.assign({icon:ic},o||{}));}

  // skin _sigMeterHTML: 3 signal bars
  function sigBars(dbfs){if(dbfs==null||dbfs===0)return 0;if(dbfs>-40)return 3;if(dbfs>-55)return 2;return 1;}
  function sigMeterHTML(dbfs){
    var bars=sigBars(dbfs);
    if(bars===0)return'<span style="font-size:11px;color:rgba(255,60,60,0.8);letter-spacing:0.5px;">&#10005; NO SIG</span>';
    var colours=['rgba(255,60,60,0.85)','rgba(255,200,40,0.85)','rgba(60,220,80,0.85)'];
    var heights=[6,9,12];
    var h='<span style="display:inline-flex;align-items:flex-end;gap:2px;margin-left:2px;">';
    for(var i=0;i<3;i++){
      var col=i<bars?colours[bars-1]:'rgba(255,255,255,0.12)';
      h+='<span style="display:inline-block;width:5px;height:'+heights[i]+'px;background:'+col+';border-radius:1px;"></span>';
    }
    return h+'</span>';
  }

  // skin rings — overlay-pane divs, CSS animation, self-removing
  var ringAC=null, ringGS=null;
  function placeRing(latlng,cls,rgb){
    /* ★ On the GPU map a ring is a zero-size marker MapLibre keeps in place, with the ring INSIDE it:
     *  the ring animates its own transform (scale + centring), which MapLibre would overwrite if it
     *  were the marker element itself. */
    if(window.__GL){
      var wrap=document.createElement('div');wrap.style.width='0';wrap.style.height='0';
      var ring=document.createElement('div');ring.className='ring '+cls;ring.style.left='0';ring.style.top='0';
      if(rgb)ring.style.borderColor='rgba('+rgb+',0.85)';
      wrap.appendChild(ring);
      var gm=new maplibregl.Marker({element:wrap,anchor:'center'}).setLngLat([latlng.lng,latlng.lat]).addTo(map._gl);
      wrap._mk=gm;wrap._tid=setTimeout(function(){gm.remove();},4400);
      return wrap;
    }
    var pane=map.getPane('overlayPane');if(!pane)return null;
    var el=document.createElement('div');
    el.className='ring '+cls;
    if(rgb)el.style.borderColor='rgba('+rgb+',0.85)';
    pane.appendChild(el);
    try{var p=map.latLngToLayerPoint(latlng);el.style.left=p.x+'px';el.style.top=p.y+'px';}catch(e){}
    el._tid=setTimeout(function(){if(el.parentNode)el.parentNode.removeChild(el);},4400);
    return el;
  }
  function removeRing(el){if(!el)return;clearTimeout(el._tid);if(el._mk){el._mk.remove();return;}if(el.parentNode)el.parentNode.removeChild(el);}

  /* ★★★ THE TILE PREWARM IS GONE, AND REMOVING IT IS THE FIX FOR WHAT IT EXISTED TO HIDE.
   *     It fetched the destination's OSM tiles before a flyTo, because Leaflet asks for tiles when
   *     it ARRIVES and the map filled in square by square behind a smooth animation (Stuart,
   *     2026-09-04: "still buffering in the tiles as it animates different zoom levels").
   *  ★★★ THERE ARE NO TILES ANY MORE — this map draws our own vector data. So it was:
   *       • dead by construction: nothing it fetched could ever be displayed;
   *       • the LAST openstreetmap.org fetch in the app, and hammering that service from three
   *         clients at once is what got us BLOCKED on 2026-09-26;
   *       • worst of all, a DELAY — every flight waited up to 600 ms for images nobody would draw,
   *         so removing it makes the animation start sooner rather than merely cost less.
   *  ★ Callers fly immediately. Keeping a (centre, zoom, done) wrapper whose only job was to call
   *    its callback would leave something for the next reader to misunderstand. */

  // skin _fitToLatest: flyToBounds AC+GS with 30% padding, rings on arrival
  function fitToLatest(acKey,gsid){
    var acLL=acKey&&acM[acKey]?acM[acKey].getLatLng():null;
    var gsLL=gsid!=null&&gsM[gsid]?gsM[gsid].getLatLng():null;
    if(!acLL)return;
    removeRing(ringAC);ringAC=null;removeRing(ringGS);ringGS=null;
    map.once('moveend',function(){
      // ★ Rings in the marker's own colour, like its pulse (see .pglow).
      if(acKey&&acM[acKey])ringAC=placeRing(acM[acKey].getLatLng(),'ring-ac',acTone((acM[acKey]._d||{}).last_seen||0).rgb);
      if(gsid!=null&&gsM[gsid])ringGS=placeRing(gsM[gsid].getLatLng(),'ring-gs',gsTone(gsM[gsid]._sig).rgb);
    });
    if(gsLL){
      var b=L.latLngBounds([acLL,gsLL]);
      var sw=b.getSouthWest(),ne=b.getNorthEast();
      var latPad=Math.max((ne.lat-sw.lat)*0.3,4),lngPad=Math.max((ne.lng-sw.lng)*0.3,4);
      var fb=L.latLngBounds([sw.lat-latPad,sw.lng-lngPad],[ne.lat+latPad,ne.lng+lngPad]);
      var fo={maxZoom:6,animate:true,duration:0.9,paddingTopLeft:L.point(60,60),paddingBottomRight:L.point(60,60)};
      // ★ Public API on purpose: getBoundsZoom/getCenter rather than the private _getBoundsCenterZoom
      //   flyToBounds uses internally. Being a tile out only means one tile arrives late, which is
      //   the very thing this is already tolerating — not worth depending on Leaflet's internals.
      map.flyToBounds(fb,fo);
    }else{
      map.flyTo(acLL,5,{animate:true,duration:0.8});
    }
  }

  function glowGSfn(gsid){
    if(glowGS!=null&&gsM[glowGS]){
      gsM[glowGS].setIcon(gsIcon(false,gsM[glowGS]._sig));
      setPulse(gsM[glowGS],'pulse-gs',null);
    }
    glowGS=gsid;
    if(gsid!=null&&gsM[gsid]){
      gsM[gsid].setIcon(gsIcon(true,gsM[gsid]._sig));
      setPulse(gsM[gsid],'pulse-gs',gsTone(gsM[gsid]._sig).rgb);
    }
  }
  function glowACfn(key){
    if(glowAC&&acM[glowAC]){
      var d=acM[glowAC]._d||{};
      acM[glowAC].setIcon(acIcon(false,d.bearing||0,d.last_seen||0));
      acM[glowAC]._sigr='';
      setPulse(acM[glowAC],'pulse-ac',null);
    }
    glowAC=key;
    if(key&&acM[key]){
      var d=acM[key]._d||{};
      acM[key].setIcon(acIcon(true,d.bearing||0,d.last_seen||0));
      acM[key]._sigr='';
      setPulse(acM[key],'pulse-ac',acTone(d.last_seen||0).rgb);
    }
  }

  /* ★★ A LONG STATION SHORTENS TO ITS FIRST PART BEFORE IT ELLIPSISES. "via Riverhead, New York,
   *  USA" at 320 pt would otherwise read "via Riverhead, Ne…"; "via Riverhead" says the same thing
   *  whole. The full name is kept in the span's title and in the aircraft card. Re-run on resize,
   *  because a rotation to landscape gives the full name room again. */
  function fitToastStation(){
    var tg=toast.querySelector('.tg');
    if(!tg||!lastFlight||!lastFlight.gs)return;
    tg.textContent='via '+lastFlight.gs;
    if(tg.scrollWidth>tg.clientWidth+1){
      var first=String(lastFlight.gs).split(',')[0].trim();
      if(first)tg.textContent='via '+first;
    }
  }
  window.addEventListener('resize',function(){setTimeout(fitToastStation,150);});
  function showToast(){
    if(!lastFlight)return;
    /* ★ Built from text nodes, not innerHTML: the station name comes from the server. */
    toast.textContent='';
    var tf=document.createElement('span');tf.className='tf';tf.textContent=lastFlight.cs||'???';toast.appendChild(tf);
    if(lastFlight.gs){
      var tg=document.createElement('span');tg.className='tg';tg.textContent='via '+lastFlight.gs;
      tg.title=lastFlight.gs;toast.appendChild(tg);
    }
    var ta=document.createElement('span');ta.className='ta';ta.textContent=age(lastFlight.t);toast.appendChild(ta);
    fitToastStation();
    toast.classList.add('on');
    if(ageTimer)clearInterval(ageTimer);
    ageTimer=setInterval(function(){
      if(lastFlight){var el=toast.querySelector('.ta');if(el)el.textContent=age(lastFlight.t);}
    },15000);
  }
  toast.addEventListener('click',function(){
    if(!lastFlight||!lastFlight.key)return;
    fitToLatest(lastFlight.key,lastFlight.gsid);
    /* ★ AND OPEN ITS CARD (Stuart, 2026-09-28: tapping the "flight received" pill should show the
     *  pop-up on the plane — the pointer turned to a hand and nothing opened). Opened NOW, not on
     *  'moveend': the card is pinned to the marker and rides the fly, and an aircraft already in view
     *  produces no move at all, so a moveend-only open would silently never happen. */
    var m=acM[lastFlight.key];
    if(m&&m.openPopup){try{m.openPopup();}catch(e){console.error('HFDL: could not open the aircraft card',e);}}
  });

  // skin _buildACPopup table — Alt row dropped (never populates upstream),
  // Tracked (tracked_km accumulated path) in its place per design review.
  function buildACPopup(a,lat,lon,hdg){
    var fl=a.flight||a.reg||a.key;
    var dist=distKm(lat,lon);
    var spd=numOr(a.gnd_spd_kts,0)?Math.round(numOr(a.gnd_spd_kts,0))+' kts':'';
    var gsN=esc(gsNames[a.gs_id]||'');
    var fk=numOr(a.freq_khz,0);
    var freq=fk?(fk/1000).toFixed(3)+' MHz':'';
    var sl=numOr(a.sig_level,0);
    // ★ The 3-bar meter beside the figure (Stuart, 2026-09-28: "I dont know what constitutes a good signal
    //   or bad one") — the SAME sigBars thresholds as the ground-station popups, so the two never disagree.
    var sig=sl?sigMeterHTML(sl)+' <span style="margin-left:4px;">'+sl.toFixed(1)+' dBFS</span>':'';
    var tk=numOr(a.tracked_km,0);
    var tracked=tk?Math.round(tk/1.852).toLocaleString()+' NM'+(spd?' &bull; '+spd:''):spd;   // ★ beta95 NM on the aviation map
    var row=function(label,val){return val?'<tr><td style="color:rgba(${T.x},0.65);padding-right:8px;white-space:nowrap;">'+label+'</td><td style="color:rgba(${T.x},0.95);">'+val+'</td></tr>':'';};
    return '<div style="font-size:13px;letter-spacing:0.8px;">'
      +'<div style="font-size:15px;font-weight:600;color:rgba(${T.x},1);margin-bottom:6px;">'+esc(fl)+(a.icao&&a.icao!==fl?' <span style="font-size:12px;color:rgba(${T.x},0.65);">'+esc(a.icao)+'</span>':'')+'</div>'
      +'<table style="border-collapse:collapse;">'
      +row('Freq',freq)
      +row('Via',gsN)
      +row('Signal',sig)
      +row('Distance',dist?Math.round(dist/1.852)+' NM':'')
      +row('Tracked',tracked)
      +row('Msgs',numOr(a.msg_count,0)||'')
      +row('Seen',age(numOr(a.last_seen,0)*1000))
      +'</table></div>';
  }

  // skin _fetchGS — fields: gs_id, location, frequencies[{freq_khz,enabled}],
  // last_sig_level, last_heard
  function fetchGS(){
    hostFetch('/addon/hfdl/groundstations').then(function(data){ if(!data) throw 0; return data; }).then(function(data){
      (Array.isArray(data)?data:[]).forEach(function(s){
        var id=s.gs_id;
        var name=s.location||('GS '+id);
        if(s.lat==null||s.lon==null)return;
        gsNames[id]=name;
        var freqs=Array.isArray(s.frequencies)?s.frequencies:[];
        var sig=numOr(s.last_sig_level,0)||null;
        var lastHeard=numOr(s.last_heard,0);
        var sigLine;
        if(sig){
          sigLine=sigMeterHTML(sig)+'<span style="font-size:11px;color:rgba(${T.x},0.60);margin-left:3px;">'+sig.toFixed(1)+' dBFS</span>';
        }else if(lastHeard>0){
          var el=Math.floor(Date.now()/1000-lastHeard),elStr;
          if(el<60)elStr=el+'s ago';else if(el<3600)elStr=Math.floor(el/60)+'m ago';
          else if(el<86400)elStr=Math.floor(el/3600)+'h '+Math.floor((el%3600)/60)+'m ago';
          else elStr=Math.floor(el/86400)+'d ago';
          sigLine='<span style="font-size:11px;color:rgba(255,80,60,0.70);">&#10005; No sig &mdash; last '+elStr+'</span>';
        }else{
          sigLine='<span style="font-size:11px;color:rgba(180,80,60,0.55);">&#10005; Never heard</span>';
        }
        var ph='<div style="font-size:14px;letter-spacing:1px;color:rgba(${T.x},0.95)">'+esc(name)+'</div>'
          +'<div style="margin-top:4px;display:flex;align-items:center;gap:6px;">'
          +'<span style="font-size:12px;color:rgba(${T.x},0.70);">Signal:</span>'+sigLine+'</div>';
        var d=distKm(s.lat,s.lon);
        if(d)ph+='<div style="margin-top:3px;font-size:12px;color:rgba(${T.x},0.65);">'+Math.round(d/1.852)+' NM from receiver</div>';
        if(freqs.length){
          ph+='<div style="margin-top:6px;">';
          freqs.forEach(function(f){
            var k=numOr(f&&f.freq_khz,0),en=!f||f.enabled!==false;
            ph+='<div style="margin:3px 0;display:flex;align-items:center;gap:5px;">'
            +'<span style="color:'+(en?'rgba(${T.x},0.9)':'rgba(${T.x},0.40)')+';min-width:66px;font-size:13px;">'+(k?(k/1000).toFixed(3)+' MHz':'?')+'</span>'
            +(en?'<span style="color:rgba(80,220,80,0.7);font-size:11px;">&#9679; ON</span>':'<span style="color:rgba(255,80,80,0.35);font-size:11px;">&#9675; off</span>')
            +'</div>';
          });
          ph+='</div>';
        }else{
          ph+='<div style="color:rgba(${T.x},0.55);font-size:12px;margin-top:4px;">No frequencies listed</div>';
        }
        if(gsM[id]){
          gsM[id].setPopupContent(ph);
          if(gsM[id]._sig!==sig){
            gsM[id]._sig=sig;
            gsM[id].setIcon(gsIcon(glowGS===id,sig));
            if(glowGS===id)setPulse(gsM[id],'pulse-gs',gsTone(sig).rgb);
          }
        }else{
          var mk=newMarker([s.lat,s.lon],gsIcon(glowGS===id,sig),{zIndexOffset:500});
          mk._sig=sig;
          mk.addTo(map).bindPopup(ph,{maxWidth:240});
          /* ★ A station that is ALREADY the glowing one when its marker is first made (the first
           *  flight arrives before the station list) pulses from birth, not from the next flight. */
          if(glowGS===id)setPulse(mk,'pulse-gs',gsTone(sig).rgb);
          gsM[id]=mk;
        }
      });
      if(pendingFit){var pf=pendingFit;pendingFit=null;fitToLatest(pf.acKey,pf.gsid);}
    }).catch(function(){});
  }

  // skin _fetchAC — latest flight detection → toast + glow + snap
  function fetchAC(){
    hostFetch('/addon/hfdl/aircraft').then(function(data){ if(!data) throw 0; return data; }).then(function(data){
      var ac=Array.isArray(data)?data:[];
      cnt.textContent=ac.length;
      // ★★★ beta97 the LIST's rows (React Native): newest first
      pageRowsTell(function(){var all=ac.filter(function(a){return a&&a.lat!=null&&a.lon!=null;});pageRowsN=all.length;return all.sort(function(a,b){return (b.last_seen||0)-(a.last_seen||0);}).slice(0,${clientMapRows()}).map(function(a){
        var d=distKm(Number(a.lat),Number(a.lon));return {key:String(a.key||a.flight||a.reg||''),name:String(a.flight||a.reg||a.key||'aircraft').slice(0,16),
          second:[a.reg&&a.reg!==a.flight?String(a.reg):'',a.type?String(a.type):'','HFDL'].filter(Boolean).join(' \u00b7 ').slice(0,60),t:(Number(a.last_seen)||0)*1000,km:d==null?null:d};});});
      /* ★ Decide whether gliding is honest at this many aircraft BEFORE moving any of them, so
       *  the class is already right for this pass rather than one poll behind. */
      var _moved=0;
      var latest=null;
      ac.forEach(function(a){
        if(a.lat==null||a.lon==null)return;
        if(!latest||a.last_seen>latest.last_seen)latest=a;
      });
      if(latest){
        var cs=latest.flight||latest.reg||latest.key||'???';
        var tsMs=latest.last_seen*1000;
        if(!lastFlight||tsMs>lastFlight.t){
          lastFlight={cs:cs,gs:gsNames[latest.gs_id]||'',t:tsMs,key:latest.key,
                      gsid:latest.gs_id!=null?latest.gs_id:null};
          showToast();
          glowGSfn(latest.gs_id!=null?latest.gs_id:null);
          glowACfn(latest.key);
          if(snapOn)pendingFit={acKey:latest.key,gsid:latest.gs_id!=null?latest.gs_id:null};
        }
      }
      var cur={};
      ac.forEach(function(a){
        if(!a.key||a.lat==null||a.lon==null)return;
        cur[a.key]=1;
        var hdg=numOr((a.true_trk_valid&&a.true_trk_deg!=null)?a.true_trk_deg:a.bearing,0);   // ★ a number or nothing: it is written into the marker's SVG
        var pop=buildACPopup(a,a.lat,a.lon,hdg);
        // icon signature: only swap the icon when its rendering changes —
        // otherwise setLatLng alone rides the CSS transition (GPU glide)
        var sig=acColour(a.last_seen)+'|'+(glowAC===a.key?1:0)+'|'+Math.round(hdg/3);
        if(acM[a.key]){
          /* ★★★ COUNT WHAT ACTUALLY MOVES, NOT WHAT EXISTS. I first gated the glide on the
           *  NUMBER OF AIRCRAFT, and Stuart corrected it: "with HFDL not all aircraft update at
           *  once... ADSB you'd have a point." Quite right — HFDL position reports arrive
           *  sporadically, so a receiver holding 600 aircraft may move a handful in a poll.
           *  Gliding those is nearly free, and switching the animation off at 600 would have
           *  killed it on exactly the busy receivers where it looks best.
           *  ★ ADS-B is the case the gate is really for: everything moving, every second. Counting
           *    MOVES rather than markers serves both without knowing which protocol is feeding it. */
          var _p=acM[a.key].getLatLng();
          if(!_p||Math.abs(_p.lat-a.lat)>1e-6||Math.abs(_p.lng-a.lon)>1e-6)_moved++;
          acM[a.key].setLatLng([a.lat,a.lon]);
          acM[a.key]._d={bearing:hdg,last_seen:a.last_seen};
          if(acM[a.key]._sigr!==sig){
            acM[a.key]._sigr=sig;
            acM[a.key].setIcon(acIcon(glowAC===a.key,hdg,a.last_seen));
            if(glowAC===a.key)setPulse(acM[a.key],'pulse-ac',acTone(a.last_seen).rgb);
          }
          if(acM[a.key].getPopup())acM[a.key].setPopupContent(pop);
        }else{
          var mk=newMarker([a.lat,a.lon],acIcon(glowAC===a.key,hdg,a.last_seen));
          mk._d={bearing:hdg,last_seen:a.last_seen};
          mk._sigr=sig;
          mk.addTo(map).bindPopup(pop,{maxWidth:220});
          // ★ Same for the aircraft: on the first poll the glow is chosen before its marker exists.
          if(glowAC===a.key)setPulse(mk,'pulse-ac',acTone(a.last_seen).rgb);
          acM[a.key]=mk;
        }
      });
      Object.keys(acM).forEach(function(k){
        if(!cur[k]){try{map.removeLayer(acM[k]);}catch(e){}delete acM[k];if(glowAC===k)glowAC=null;}
      });
      fetchGS();
      /* ★ Decided from the moves this poll actually made — see the note where _moved is
       *  counted. Re-evaluated every time, so a burst switches the glide off and a quiet
       *  minute brings it straight back. */
      if(window.__acGlideCheck)window.__acGlideCheck(_moved);
    }).catch(function(){cnt.textContent='\\u2715';});
  }
  fetchAC();
  setInterval(fetchAC,5000);
}

// ════════ ADS-B 1090 (V12) — beta96 stage 6: ADS-B mode's screen is the AIR & SEA map ('airsea') ════════
/* ★★★ The ADS-B page ('adsb') is retired: the live report's aircraft arrive as the AIR & SEA map's _adsb items (the
 *  track block below hands them to the same shared layer, acMake), and its two warnings live here. */
if(KIND==='airsea'){
  /* ★★★ beta97 the feed warning is the cards' NOTICE (MapChrome, under the pill) — the page draws no banner of its own */
}

// ════════ NDB (V12) — the shared beacon layer, fed by React Native ════════
/* ★★ ADS-B'S PATTERN: web/mapkit/ndblayer.js draws every beacon at its published position with a 3-bar meter, the faint
 *  unheard ones, the receiver and a selected beacon's line to it, and ADS-B's own NM rings (VibeAdsbLayer.shared — which
 *  is why the ADS-B layer is injected first). Reports arrive by injection (__ndbPush): the app's spectrum socket already
 *  carries them. The layer takes the VibeMapGL instance (GLVM) on the GPU map, else the Leaflet map — never the compat
 *  adapter, which it does not know. A marker tapped is posted back (ndbSel) so the live list's row follows. */
/* ★★★ beta96 (docs/v12/ONE-MAP.md stage 8): NDB is a live state of the AIR & SEA map — the beacon layer joins THIS page's
 *  map while NDB is live (made on the first report, gone on __ndbOff). The page's own house (the track layer draws it) and
 *  its auto fit (trkFitMake: the beacons heard are among its points) are the map's; an aircraft under a press wins it. */
/* ★★ the ⓘ legend's live sections (NDB · VOR · SONDES): shown only while that layer is on the map */
var legLive={};
function legShow(k,on){if(!!legLive[k]===!!on)return;legLive[k]=!!on;var els=document.querySelectorAll('.lgLive[data-l="'+k+'"]');for(var i=0;i<els.length;i++)els[i].style.display=on?'':'none';}
if(KIND==='airsea'){
  var NDB_PREFS=${jsJson(opts?.ndbPrefs ?? null)};
  var ndbLayer=null;
  function ndbMake(){
    if(ndbLayer||!window.VibeNdbLayer)return ndbLayer;
    try{
      ndbLayer=VibeNdbLayer.create(GLVM||map,{
        receiver:(RX_LAT||RX_LON)?{lat:RX_LAT,lon:RX_LON}:null,
        theme:'dark',prefs:NDB_PREFS||undefined,autoFit:false,drawReceiver:false,
        yieldClick:function(x,y,t){try{return !!(acLayer&&acLayer.pickAt&&acLayer.pickAt(x,y,t));}catch(e){return false;}},
        onSelect:function(k){if(window.ReactNativeWebView)window.ReactNativeWebView.postMessage(JSON.stringify({t:'ndbSel',key:k||null}));}
      });
    }catch(e){console.error('NDB layer could not start',e);ndbLayer=null;}
    return ndbLayer;
  }
  window.__ndbPush=function(json){
    try{
      var d=JSON.parse(json);if(!d||!Array.isArray(d.beacons))return;
      var L2=ndbMake();if(L2)L2.update(d.beacons,Array.isArray(d.unheard)?d.unheard:[]);
      legShow('ndb',true);
      var af=typeof trkFitMake==='function'?trkFitMake():null;if(af)af.poke();
    }catch(e){console.error('NDB: bad report',e);}
  };
  window.__ndbOff=function(){try{if(ndbLayer)ndbLayer.destroy();}catch(e){console.error('NDB off',e);}ndbLayer=null;legShow('ndb',false);};
  window.__ndbFocus=function(k){try{var L3=ndbMake();if(L3){var af=typeof trkFitMake==='function'?trkFitMake():null;if(af)af.pause();L3.focus(String(k));}}catch(e){console.error('NDB focus',e);}};
  window.__ndbSelect=function(k){try{var L3=ndbMake();if(L3)L3.select(String(k||''));}catch(e){console.error('NDB select',e);}};
  window.__ndbPrefs=function(p){try{var L4=ndbMake();if(L4)L4.setPrefs(p);}catch(e){console.error('NDB prefs',e);}};
  if(window.__pendingNdb){window.__ndbPush(window.__pendingNdb);window.__pendingNdb=null;}
}
// ════════ V12 AIS / APRS — the shared track layer, fed by React Native ════════
/* ★★★ THE LAYER DRAWS THE SHIPS AND STATIONS (web/mapkit/tracklayer.js, the web client's same file): the glide, the fade,
 *  a tapped one's track and its card. Each item arrives with its icon, label and card already made (src/services/tracks.ts
 *  — one rule, two readers with the web), so this page holds no copy of what a ship looks like. A track is asked of React
 *  Native (AIS: the server's ais_trail; APRS: the list's own), answered through __trkTrail. */
if(KIND==='ais'||KIND==='aprs'||KIND==='dsc'||KIND==='ism'||KIND==='navtex'||KIND==='sondes'||KIND==='avdata'||KIND==='vormap'||KIND==='airsea'){
  var trkLayer=null,trkWait={},trkWantFocus=null;
  /* ★★ beta96 THE ROUTE (src/utils/meshRoute.ts; Stuart 11-26): a tap on a node opens its card and zooms in; the card's
   *  ROUTE key (and React Native's, the pad's — __trkRoute) draws its route hop by hop and fits the whole path; ROUTE again,
   *  another node or the card closing clears it. React Native hears {t:'trkRoute',key} to light its own key. */
  ${kind === 'ism' ? MESH_ROUTE_JS : ''}
  var trkRt={},trkRtH=null,trkRtKey=null;
  function trkRtBtn(){var bs=document.querySelectorAll('.vmrBtn[data-rtk]');for(var i=0;i<bs.length;i++){var on=!!trkRtKey&&bs[i].getAttribute('data-rtk')===trkRtKey;
    var lb=bs[i].getAttribute('data-lbl')==='HEARD BY'?'HEARD BY':'ROUTE';bs[i].setAttribute('aria-pressed',String(on));bs[i].textContent=on?'HIDE '+lb:lb;}}
  window.__trkRoute=function(k){trkRoute(k==null?null:String(k));};
  /* ★★ beta96 A SELECTION HOLDS THE VIEW (Stuart's 11-26 recording: a node picked on the ISM mesh map was flown to, then the
   *  next refresh glided back out). Any selection — a row (__trkFocus), a tap on the map, a route shown — PAUSES the auto
   *  fit until FIT is pressed or the selection is cleared (then it resumes). Not while the ADS-B layer owns the camera. */
  var trkSelHeld=false,trkSelNow=null;
  function trkSelFit(k){try{var af=trkFitMake();if(!af||!af.state||(acLayer&&trkCam!=='track'))return;var st=af.state();
    if(k!=null){trkSelNow=String(k);if(st.on){if(!st.paused)af.pause();trkSelHeld=true;}}
    else{trkSelNow=null;if(trkSelHeld){trkSelHeld=false;if(st.on&&st.paused)af.resume();}}}catch(e){console.error('tracks hold',e);}}
  function trkRoute(k){try{var same=k!=null&&trkRtKey===String(k),had=trkRtKey;if(trkRtH){trkRtH.clear();trkRtH=null;}trkRtKey=null;
    var rt=k!=null&&!same&&trkRt[String(k)];
    if(rt&&typeof meshRouteDraw==='function'){trkRtH=meshRouteDraw(map,L,rt);trkRtKey=String(k);}
    window.__trkRouteShown=!!trkRtH;trkRtBtn();if(had!==trkRtKey)trkPost({t:'trkRoute',key:trkRtKey});}catch(e){console.error('mesh route',e);}}
  /* ★★★ b98-2 THE LINES COME WITH THE CARD (Stuart 11-29 — web mapChrome.ts markSel's rule): a node newly chosen (a tap on its
   *  marker, a LIST row) draws its HEARD BY / ROUTE lines at once, fitted; the key then hides them */
  function trkRouteOn(k){if(KIND!=='ism'||k==null)return;k=String(k);if(trkRtKey!==k&&trkRt[k])trkRoute(k);}
  function trkPost(o){if(window.ReactNativeWebView)window.ReactNativeWebView.postMessage(JSON.stringify(o));}
  function trkMake(){
    if(trkLayer||!window.VibeTrackLayer)return trkLayer;
    try{
      trkLayer=VibeTrackLayer.create(map,L,{
        receiver:(RX_LAT||RX_LON)?{lat:RX_LAT,lon:RX_LON}:null,
        icon:function(it){return it&&it._ic?it._ic:{html:'',w:20,h:20};},
        label:function(it){return it&&it._lb?String(it._lb):'';},
        card:function(it){return it&&it._cd?String(it._cd):'';},
        heard:function(it){return it&&it._h?Number(it._h)||0:0;},
        labelRank:function(it){return it&&it._rk!=null?Number(it._rk)||0:0;},
        arc:function(it){return !!(it&&it._arc);},
        shape:function(it){return it&&it._sh?it._sh:null;},
        // ★★ 12-12 the ISM mesh map's nodes gather when zoomed out, gentler (18 px) than the default 30 (Stuart: ~964 nodes lagged)
        cluster:function(it){return KIND==='ism'?'i':it&&it._cl?String(it._cl):'';},
        clusterZoom:8,clusterPx:KIND==='ism'?18:undefined,clusterAlways:['m'],yieldGroups:['m'],
        aria:function(it){return it&&(it._aria||it._lb)?String(it._aria||it._lb):'';},
        onCard:function(k,el){
          if(KIND==='ism'){var rb=el.querySelector('.vmrBtn[data-rtk]');   // ★★ beta96 the card's ROUTE key
            if(rb){rb.addEventListener('click',function(ev){ev.stopPropagation();trkRoute(rb.getAttribute('data-rtk'));});trkRtBtn();}return;}
          // ★ V12 the NAVTEX cards: the gallery text is React Native's to fetch (the read auth), and so is TRANSLATE
          var pre=el.querySelector('.nvTx');if(!pre)return;
          var f=pre.getAttribute('data-f')||'';var b=el.querySelector('.nvTr');
          if(b)b.addEventListener('click',function(){trkPost({t:'trkTr',f:f});});
          trkPost({t:'trkCard',f:f,title:b?(b.getAttribute('data-title')||''):''});
        },
        /* ★★ b102 AIR & SEA = the web's zooms (main.ts asViewOpts: labelZoom 3, focusZoom 6 — the SHIPPING map's, as 7f85e683a
         *  meant for both; the app had kept the aviation map's 5/8, so ship / NAVTEX / sonde names showed two zooms later) */
        labelZoom:KIND==='ism'?6:KIND==='navtex'||KIND==='airsea'?3:KIND==='sondes'?5:KIND==='avdata'?5:KIND==='vormap'?6:undefined,focusZoom:KIND==='ism'?11:KIND==='navtex'||KIND==='airsea'?6:KIND==='sondes'?9:KIND==='avdata'?8:undefined,
        // ★★ b101 EVERY item's track at once where the items carry one (_trk: the sondes — sondes.ts sondeTrackItems)
        allTrails:function(){var o=[];for(var i=0;i<trkAll.length;i++){var it=trkAll[i];if(it&&it._trk&&Array.isArray(it._trk.pts))o.push({key:String(it.key),pts:it._trk.pts,cols:it._trk.cols});}return o;},
        trail:function(key,done){
          trkWait[key]=done;trkPost({t:'trkTrail',key:String(key)});
          setTimeout(function(){if(trkWait[key]===done){delete trkWait[key];done([]);}},8000);
        },
        onSelect:function(k){trkPost({t:'trkSel',key:k==null?null:String(k)});trkSelFit(k);
          if(KIND==='ism'){if(trkRtKey&&String(k)!==trkRtKey)trkRoute(null);   // ★★ beta96 another node / the card closed: no route
            if(k!=null)setTimeout(function(){try{if(trkLayer)trkLayer.focus(String(k));}catch(e){}},0);
            trkRouteOn(k);}},   // ★★ a tap zooms in too; ★★★ b98-2 and its lines are drawn
        /* ★★ beta96 THE CLICK ORDER (receiver → points → lines → areas): a press on an AREA's marker (a sea area's name, an
         *  area warning, a forecast arrow) goes to an aircraft under it first (Stuart's community-map bug) */
        yieldClick:function(it,ev){if(!acLayer||!acLayer.pickAt||!it||!(it._nofit||it._cl==='m'||(it._sh&&it._sh.kind==='area')))return false;
          var t=(ev&&ev.changedTouches&&ev.changedTouches[0])||ev;return !!acLayer.pickAt(t.clientX,t.clientY,!!(ev&&(ev.changedTouches||ev.pointerType==='touch')));},
        firstFit:(KIND==='avdata'||!window.VibeAutoFit)?undefined:false   // ★ beta92 the shared auto fit frames it (trkFitMake)
      });
      /* ★★ beta95 THE SEA AREAS WORLDWIDE: the shipping maps tell React Native where the view is (padded, rounded out to 2°),
       *  which sends the areas in it — at most once per settled move. */
      if((KIND==='navtex'||KIND==='ais'||KIND==='airsea')&&trkLayer.viewBox){
        var vbLast='',vbT=0;
        var vbSend=function(){var b=trkLayer&&trkLayer.viewBox();if(!b)return;
          var r=[Math.floor(b[0]/2)*2,Math.floor(b[1]/2)*2,Math.ceil(b[2]/2)*2,Math.ceil(b[3]/2)*2],k=r.join(',');
          if(k!==vbLast){vbLast=k;trkPost({t:'trkView',b:r});}};
        map.on('moveend',function(){clearTimeout(vbT);vbT=setTimeout(vbSend,400);});
        setTimeout(vbSend,600);
      }
    }catch(e){console.error('track layer could not start',e);trkLayer=null;}
    return trkLayer;
  }
  /* ★★★ beta92 THE AUTO FIT (src/utils/mapAutoFit.ts — the ADS-B map's): every item heard and the receiver, glided to as
   *  they come and go; the FIT key is its AUTO key (on · paused by a touch · off). Not on the aviation map: its aircraft
   *  are the ADS-B layer's, whose own AUTO / FIT keys frame them. */
  var trkFit=null;
  /* ★★★ beta97 FIT TO ONE LAYER (the AIR & SEA map — Stuart 11-27): the shared auto fit owns the camera and frames ONE layer, the
   *  one React Native says (__cardsFitTo: the viewer's pick, else ADS-B where there is ADS-B, else the live mode's, else what
   *  moves; '' = nothing — the map keeps where it is); the furthest 5 % (≥ 8 points) left out, measured from the receiver
   *  (mapCards.ts trimOutliers, the same rule). Each item's layer is its _fg (mapChrome fitGroupOf, tagged by React Native). */
  var trkAll=[],trkFitG='';
  function trkTrim(p,rx){if(p.length<8)return p;var D=Math.PI/180;
    var med=function(a){var s=a.slice().sort(function(x,y){return x-y;});return s[s.length>>1];};
    var c=rx&&isFinite(rx.lat)&&isFinite(rx.lon)?rx:{lat:med(p.map(function(q){return q[0];})),lon:med(p.map(function(q){return q[1];}))};
    var km=function(q){var dp=(q[0]-c.lat)*D,dl=(q[1]-c.lon)*D,h=Math.sin(dp/2)*Math.sin(dp/2)+Math.cos(c.lat*D)*Math.cos(q[0]*D)*Math.sin(dl/2)*Math.sin(dl/2);return 12742*Math.asin(Math.min(1,Math.sqrt(h)));};
    var d=p.map(function(q){return{q:q,k:km(q)};}).sort(function(x,y){return x.k-y.k;});
    var drop=Math.max(1,Math.ceil(p.length*0.05));return d.slice(0,d.length-drop).map(function(x){return x.q;});}
  function trkFitPoints(l){if(!trkFitG)return[];var p=[];
    for(var i=0;i<trkAll.length;i++){var it=trkAll[i];if(!it||it._fg!==trkFitG)continue;var la=Number(it.lat),lo=Number(it.lon);if(isFinite(la)&&isFinite(lo))p.push([la,lo]);}
    if(trkFitG==='other'&&ndbLayer&&ndbLayer.points){var q=ndbLayer.points();if(q.length)p=p.concat(q);}
    var rx=null;try{rx=l&&l.receiver?l.receiver():null;}catch(e){}
    return trkTrim(p,rx);}
  window.__cardsFitTo=function(g){var was=trkFitG;trkFitG=String(g||'');if(was!==trkFitG){var af=trkFitMake();if(af&&trkFitG)af.fitNow();}};
  function trkFitMake(){
    if(trkFit||KIND==='avdata'||!window.VibeAutoFit)return trkFit;
    var l=trkMake();if(!l)return null;
    try{trkFit=VibeAutoFit.attach(map,{points:function(){if(KIND==='airsea')return trkFitPoints(l);var p=l.points();return p;},receiver:function(){return l.receiver();},
      button:null,what:${JSON.stringify(trkWhat(kind))}});}
    catch(e){console.error('auto fit could not start',e);trkFit=null;}
    return trkFit;
  }
  /* ★★★ V12 beta90 THE AVIATION MAP ON THE ADS-B MAP (Stuart, 2026-11-21): an item with _adsb (aviationMap.ts avPlaneAdsb)
   *  is drawn by the ADS-B layer — its silhouettes, tones, rings, AUTO / FIT, the glide to each new fix, the heading from
   *  the last two fixes — the rest (HFDL ground stations) by the track layer. The web's TrackView aircraft:true. */
  var acLayer=null,acHexKey={},acKeyHex={},acObst=null;
  /* ★★★ beta97 the layer builds NO keys (keys:false): the MAP card's React Native keys call its actions (__cardsCtl) and
   *  hear its state (onCtl → cardsState) */
  /* ★★ beta96 stage 6 the ADS-B layer's toggles (AUTO · FIT · RINGS · RANGE · LABELS) on the AIR & SEA map, remembered per
   *  device as the ADS-B map's were (adsbPrefs → React Native → storage, never back into the page's source) */
  var ADSB_PREFS=${jsJson(opts?.adsbPrefs ?? null)};
  function acMake(){
    if(acLayer||(KIND!=='avdata'&&KIND!=='airsea')||!window.VibeAdsbLayer)return acLayer;
    /* ★ beta91 the owner's logos / silhouettes on this server, as on the ADS-B map (adsbMake) — the datalink's aircraft carry
     *  the same keys now (vibe_aircraft_info.h) */
    try{acLayer=VibeAdsbLayer.create(GLVM?GLVM.map:map,{keys:false,onCtl:function(){if(window.__cardsTell)window.__cardsTell(true);},receiver:(RX_LAT||RX_LON)?{lat:RX_LAT,lon:RX_LON}:null,theme:'dark',sparseLegend:true,drawReceiver:false,
      prefs:KIND==='airsea'&&ADSB_PREFS?ADSB_PREFS:undefined,
      onPrefs:KIND==='airsea'?function(p){trkPost({t:'adsbPrefs',prefs:p});}:undefined,
      imageBase:${jsJson(opts?.local ? null : (opts?.radioUrl || baseUrl).replace(/\/+$/, '') + '/adsb/')},
      onSelect:function(h){trkPost({t:'trkSel',key:h&&acHexKey[h]?acHexKey[h]:null});}});window.__acLayer=acLayer;
      if(acObst&&acLayer.setObstacle)acLayer.setObstacle(acObst);
      if(KIND==='airsea')trkCameraApply();}
    catch(e){console.error('aircraft layer could not start',e);acLayer=null;}
    return acLayer;
  }
  window.__trkPush=function(json){
    try{
      var a=JSON.parse(json);if(!Array.isArray(a))return;
      trkAll=a;   // ★★★ beta97 FIT TO's points (trkFitPoints)
      if(KIND==='ism'){trkRt={};for(var r0=0;r0<a.length;r0++)if(a[r0]&&a[r0]._rt)trkRt[String(a[r0].key)]=a[r0]._rt;}   // ★★ beta96
      if(KIND==='airsea'){var hv=false,hs=false,hvs=false,hss=false;for(var j2=0;j2<a.length;j2++){var kk=String(a[j2]&&a[j2].key||'');if(kk.indexOf('vor:')===0)hv=true;else if(kk.indexOf('sd:')===0)hs=true;else if(kk.indexOf('vos:')===0)hvs=true;else if(kk.indexOf('sds:')===0)hss=true;}
        var htr=false;for(var j3=0;j3<a.length;j3++){if(a[j3]&&a[j3]._trk&&String(a[j3].key||'').indexOf('sd:')===0){htr=true;break;}}
        legShow('vor',hv);legShow('sondes',hs);legShow('vos',hvs);legShow('sds',hss);legShow('sdtrk',htr);}   // ★ maps2 the remembered ones' rows too
      var l=trkMake();if(!l)return;
      var ac=KIND==='airsea'&&!acLayer&&!a.some(function(it){return it&&it._adsb;})?null:acMake();   // ★ beta96 AIR & SEA: made when the first aircraft comes
      if(ac){var rest=[],planes=[];acHexKey={};acKeyHex={};
        for(var i=0;i<a.length;i++){var it=a[i],x=it&&it._adsb;
          if(x&&typeof x.hex==='string'){planes.push(x);acHexKey[x.hex]=String(it.key);acKeyHex[String(it.key)]=x.hex;}else rest.push(it);}
        l.update(rest);try{ac.update(planes);}catch(e){console.error('aircraft update',e);}}
      else l.update(a);
      var af=trkFitMake();
      if(trkWantFocus){var k=trkWantFocus;trkWantFocus=null;if(af)af.pause();setTimeout(function(){try{l.focus(k);}catch(e){}},80);}
      else if(af)af.poke();
    }catch(e){console.error('tracks: bad report',e);}
  };
  /* ★★ beta96 whose camera: 'aircraft' = the ADS-B layer's AUTO / FIT (aviation live), 'track' = the shared auto fit */
  var trkCam='aircraft',acAuto=null;
  function trkCameraApply(){try{var af=trkFitMake();
    if(!acLayer)return;
    if(trkCam==='track'){if(acAuto===null)acAuto=!!acLayer.prefs().autoZoom;acLayer.setPrefs({autoZoom:false});if(af){af.resume();}}
    else{if(acAuto!==null){acLayer.setPrefs({autoZoom:acAuto});acAuto=null;}if(af)af.pause();}
  }catch(e){console.error('tracks camera',e);}}
  /* ★★★ beta97 on the AIR & SEA map the shared auto fit ALWAYS owns the camera (FIT TO frames one layer, aircraft included) */
  window.__trkCamera=function(o){trkCam=KIND==='airsea'||o==='track'?'track':'aircraft';trkCameraApply();};
  window.__trkFit=function(){try{var af=trkFitMake();if(af){af.fitNow();return;}var l=trkMake();if(l)l.fit();}catch(e){console.error('tracks fit',e);}};
  /* ★ V12 2026-11-16 the AVIATION MAP's AIRPORTS layer: the basemap profile, live. A map pack that predates 'aero-plain'
   *  says no — then the airport layers are switched by name. */
  window.__trkProfile=function(name){try{
    // ★ beta96 'airsea' / 'airsea-plain' on an older pack: its aero profile, then the ports by name
    var sea=name==='airsea'||name==='airsea-plain',base=name==='airsea'?'aero':name==='airsea-plain'?'aero-plain':name;
    if(GLVM){if(GLVM.setProfile(name)===false){if(sea)GLVM.setProfile(base);var m=GLVM.map;['airports-4','airports-6','airports-7','airports-8','runways','runway-ends'].forEach(function(id){
      if(m.getLayer(id))m.setLayoutProperty(id,'visibility',base==='aero-plain'?'none':'visible');});if(sea&&m.getLayer('ports'))m.setLayoutProperty('ports','visibility','visible');}}
    else if(VM&&VM.setProfile){if(VM.setProfile(name)===false&&sea)VM.setProfile(base);}
    /* ★★ b102 ONCE MORE WHEN THE GPU MAP IS READY: a profile asked for while its style was still loading only set the name
     *  (no layers to switch yet), so the map kept the build-time 'aero' — no PORTS on the app's AIR & SEA map, where the
     *  web draws them ('airsea'). The latest name asked for wins. */
    window.__trkProfWant=name;
    if(GLVM&&GLVM.ready&&!window.__trkProfReady){window.__trkProfReady=true;GLVM.ready.then(function(){
      if(window.__trkProfWant)window.__trkProfile(window.__trkProfWant);},function(){});}
  }catch(e){console.error('tracks profile',e);}};
  window.__trkTrail=function(key,pts){var d=trkWait[key];if(!d)return;delete trkWait[key];d(Array.isArray(pts)?pts:[]);};
  /* ★ A row chosen (the live list, or the APRS box before the map was up): before the first items, when they come. */
  window.__trkFocus=function(k){try{var hx=acKeyHex[String(k)];if(hx&&acLayer){acLayer.focus(hx);return;}
    var l=trkMake();var af=trkFitMake();trkSelFit(String(k));   // ★ a row chosen is where the person wants the map (ADS-B's focus) — held until FIT or the selection is cleared
    if(!l||!l.focus(String(k)))trkWantFocus=String(k);else trkRouteOn(k);}catch(e){console.error('tracks focus',e);}};   // ★★★ b98-2 a row's node: its lines too
  window.__trkListW=function(w,h){document.documentElement.style.setProperty('--adsbListW',(Math.max(0,Number(w)||0))+'px');
    /* ★ beta96 the aircraft keep out from under the list (the ADS-B map's obstacle: 10 px in from the corner, EDGE) */
    acObst=w>0&&h>0?{corner:'bottom-left',w:Number(w)+20,h:Number(h)+20}:null;
    try{if(acLayer&&acLayer.setObstacle)acLayer.setObstacle(acObst);}catch(e){console.error('aircraft obstacle',e);}};
  /* ★ V12 the NAVTEX cards: the text React Native fetched, TRANSLATE drawn when the phone can, and what it gave. Set as
   *  TEXT (textContent) — never parsed as HTML. */
  function trkCardEls(f){var c=document.querySelector('.vtl-card');if(!c)return null;var pre=c.querySelector('.nvTx');
    if(!pre||pre.getAttribute('data-f')!==f)return null;return {pre:pre,b:c.querySelector('.nvTr'),n:c.querySelector('.nvTrNote')};}
  window.__trkCardText=function(f,text){var e=trkCardEls(f);if(e)e.pre.textContent=String(text);};
  window.__trkCardTrOk=function(f,words){var e=trkCardEls(f);if(e&&e.b){e.b.hidden=false;e.b.setAttribute('aria-label',String(words||'Translate'));}};
  window.__trkCardTr=function(f,text,note,showing,busy){var e=trkCardEls(f);if(!e)return;
    if(text!=null)e.pre.textContent=String(text);
    if(e.b){e.b.textContent=busy?'TRANSLATING\u2026':showing?'ORIGINAL':'TRANSLATE';e.b.classList.toggle('on',!!showing);}
    if(e.n){e.n.textContent=String(note||'');e.n.hidden=!note;}};
  window.__trkNote=function(t){var n=document.getElementById('trkNote');
    if(!t){if(n)n.remove();return;}
    if(!n){n=document.createElement('div');n.id='trkNote';n.style.cssText='position:absolute;left:50%;top:56px;transform:translateX(-50%);background:rgba(10,14,20,.9);color:#dfe7ef;padding:6px 10px;border-radius:6px;z-index:950;font:12px ui-monospace,Menlo,monospace;pointer-events:none';document.body.appendChild(n);}
    n.textContent=String(t);};
  trkFitMake();   // ★ the auto fit runs from the start (on), even before the first report
  /* ★★★ beta97 THE MAP CARDS' BRIDGE (MapChrome): React Native's MAP card keys, its zoom keys, its scale and the KEY.
   *  The aircraft camera is the ADS-B layer's keys (in their detached host); the track camera the shared auto fit. */
  function useAc(){return !!acLayer&&!!acLayer.actions&&(KIND==='avdata'||(KIND!=='airsea'&&trkCam==='aircraft'));}
  window.__cardsCtl=function(k){try{
    var A=acLayer&&acLayer.actions;
    if(k==='auto'){if(useAc())A.auto();else{var af=trkFitMake();if(af){var st=af.state();if(st.on&&st.paused)af.resume();else af.set(!st.on);}}}
    /* ★ FIT = frame it now and AUTO carries on */
    else if(k==='fit'){if(useAc()){if(acLayer.ctlState().auto!=='on')A.auto();}else window.__trkFit();}
    else if(k==='centre'){if(useAc())A.centre();else{var mm=GLVM?GLVM.map:map;if(RX_LAT||RX_LON){if(mm.easeTo)mm.easeTo({center:[RX_LON,RX_LAT]});else mm.panTo([RX_LAT,RX_LON]);}}}
    else if(A&&(k==='rings'||k==='range'||k==='labels'))A[k]();
  }catch(e){console.error('cards ctl',e);}cardsTell(true);};
  window.__cardsZoom=function(d){try{var mm=GLVM?GLVM.map:map;if(d>0)mm.zoomIn();else mm.zoomOut();}catch(e){}};
  /* ★★★ beta97 the KEY: the MAP card's fold — the page's legend (#legbody) and the ADS-B layer's key, READ into React Native
   *  (mapLegend.ts); re-read every 2 s while open (the range outline's words change); the page draws no panel */
  function legRootsT(){return [legBody,document.querySelector('.vsadsb-leg')];}
  window.__cardsKey=function(on){legOn=!!on;if(legT){clearInterval(legT);legT=null;}
    if(legOn){legTell(legRootsT(),trkPost,true);legT=setInterval(function(){legTell(legRootsT(),trkPost,false);},2000);}};
  var cardsSig='';
  function cardsTell(force){try{
    var auto='off',ac=useAc(),cs=acLayer&&acLayer.ctlState?acLayer.ctlState():null;
    if(ac&&cs)auto=cs.auto;
    else{var af=trkFit;if(af){var st=af.state();auto=st.on?(st.paused?'paused':'on'):'off';}}
    var mm=GLVM?GLVM.map:map,c=mm.getCenter(),z=mm.getZoom(),gl=!!(mm.getCanvas);
    var mpp=40075016.686*Math.cos((c.lat||0)*Math.PI/180)/((gl?512:256)*Math.pow(2,z));
    var o={t:'cardsState',auto:auto,aircraft:!!cs&&ac,rings:!!(cs&&cs.rings),range:!!(cs&&cs.range),rangeOffered:!!(cs&&cs.rangeOffered),
      labels:!cs||cs.labels!==false,mpp:Math.round(mpp*100)/100,
      card:!!document.querySelector('.vtl-card:not([hidden]),.maplibregl-popup,.leaflet-popup')};   // ★★★ 12-15 an item card is open (the LIST's fold)
    var sig=JSON.stringify(o);if(!force&&sig===cardsSig)return;cardsSig=sig;trkPost(o);}catch(e){}}
  window.__cardsTell=cardsTell;
  window.__cardsArea=function(t,r,b,l){var s=document.documentElement.style;s.setProperty('--caT',(Math.max(0,Number(t)||0))+'px');
    s.setProperty('--caR',(Math.max(0,Number(r)||0))+'px');s.setProperty('--caB',(Math.max(0,Number(b)||0))+'px');s.setProperty('--caL',(Math.max(0,Number(l)||0))+'px');};
  window.__cardsBr=function(px){document.documentElement.style.setProperty('--cardsBrB',(Math.max(0,Number(px)||0))+'px');};
  /* ★★★ 12-15 the folded LIST's chip pressed while an item card is open: the card shuts (its × does the same) */
  window.__cardShut=function(){try{var l=trkLayer;if(l&&l.select){l.select(null);trkSelFit(null);trkPost({t:'trkSel',key:null});}}catch(e){console.error('tracks shut',e);}
    try{if(acLayer&&acLayer.deselect)acLayer.deselect();}catch(e){console.error('aircraft shut',e);}cardsTell(true);};
  setInterval(function(){if(document.visibilityState!=='hidden')cardsTell(false);},1000);
  (function(){var mm=GLVM?GLVM.map:map;try{mm.on('moveend',function(){cardsTell(false);});
    /* ★ a tap on the map folds the open card (the web's rule) — a tap, not a drag */
    mm.on('click',function(){trkPost({t:'mapTap'});});}catch(e){}})();
  if(window.__pendingTrk){window.__trkPush(window.__pendingTrk);window.__pendingTrk=null;}
}

// ════════ DIGI / CW spots (skin lsv-digmap / lsv-cwmap parity) ════════
if(KIND==='digi'||KIND==='cw'){
  var isCW=(KIND==='cw');
  /* ★★★ NO COUNT CAP. This held the newest 500 spot REPORTS, so with every filter on All the map
   *  topped out near 500 and then dropped older stations as new decodes arrived (Stuart, 2026-09-28:
   *  "a user said they wanted to see all spots"). The map draws one marker per call|band|mode, so
   *  that is all we keep: the newest report per station replaces its older one. Memory now grows with
   *  the number of distinct stations heard, not with time, and the markers are GPU circles. */
  var spots=[], byKey={}, markers={};
  var digiFit=null;   // ★ beta92 the shared auto fit (attached below, beside the FIT key)
  /* ★★★ beta97 THE CARDS (every spots map): no filter row — MODE / BAND / RADIO / the window are plain values the MAP card sets
   *  (__digiSet / __digiWin); the code below reads .value either way */
  function stSel(v,opts){var o={value:v,hidden:true,innerHTML:'',options:(opts||[]).map(function(x){return{value:x};}),_l:[],
    addEventListener:function(t,f){o._l.push(f);},fire:function(){o._l.forEach(function(f){try{f();}catch(e){}});}};return o;}
  var bOff={}, mOff={};   // ★★★ b101 the BAND / MODE chips switched off (the amateur map's multi-chip filter: __digiOff)
  var fMode=stSel('ALL'), fBand=stSel('ALL'), fRadio=stSel(''),
      fAge=${kind === 'digi' && storeWindows ? "stSel('24h',['2m','15m','1h','24h','7d','30d','ALL'])" : kind === 'digi' ? "stSel('2m',['ALL','2m','5m','15m','30m','1h'])" : "stSel('15m',['ALL','15m','30m','1h','3h'])"};

  // skin BAND_COLOUR — markers coloured by band, sized by SNR
  var BAND_COLOUR={'2200m':'#9b30d9','630m':'#c71585','160m':'#e8001e','80m':'#ff5500','60m':'#ff8c00',
    '40m':'#ffd700','30m':'#aacc00','20m':'#00cc44','17m':'#00ccaa','15m':'#00aaff','12m':'#0055ff','11m':'#6600ff','10m':'#cc00cc'};
  var BAND_RANGES={'2200m':[135700,137800],'630m':[472000,479000],'160m':[1800000,2000000],'80m':[3500000,4000000],
    '60m':[5250000,5450000],'40m':[7000000,7300000],'30m':[10100000,10150000],'20m':[14000000,14350000],
    '17m':[18068000,18168000],'15m':[21000000,21450000],'12m':[24890000,24990000],'11m':[26965000,27405000],'10m':[28000000,29700000],
    '6m':[50000000,54000000],'4m':[70000000,70500000],'2m':[144000000,148000000],'70cm':[420000000,450000000],'23cm':[1240000000,1300000000]};
  var BAND_ORDER=['2200m','630m','160m','80m','60m','40m','30m','20m','17m','15m','12m','11m','10m','6m','4m','2m','70cm','23cm'];

  function spotHz(f){f=numOr(f,0);if(!f)return 0;return f<1000?Math.round(f*1e6):Math.round(f);}
  function bandFromHz(hz){for(var b in BAND_RANGES){var r=BAND_RANGES[b];if(hz>=r[0]&&hz<=r[1])return b;}return null;}
  function spotBand(s){return s.band||bandFromHz(spotHz(s.freq))||null;}
  function key(s){return (s.call||'?')+'|'+(s.band||'')+'|'+(s.mode||'');}
  // skin _snrStyle: size + glow from SNR
  function snrStyle(snr){
    var v=(snr===undefined||snr===null||isNaN(parseFloat(snr)))?-99:parseFloat(snr);
    if(v>=0)  return{r:8,op:0.92,glow:true};
    if(v>=-20)return{r:6,op:0.80,glow:false};
    return      {r:4,op:0.55,glow:false};
  }
  /* ★★★ beta96 THE AMATEUR MAP's SCOPE (src/services/mapScope.ts, pushed by React Native — __amScope): OTHER RADIOS ON THIS
   *  SERVER off = a station another radio heard is hidden (an untagged one stays); THIS SESSION = first heard since the map
   *  opened (each entry observed from when this page first saw it, where the store gives no time); SHOW = the layers drawn. */
  var amSc={mine:'',others:true,t0:0},amSeen={},amSeenN=0,rnShow=false,spotsOn=true;
  function amScR(r){return amSc.others||!amSc.mine||!r||!r.length||r.indexOf(amSc.mine)>=0;}
  function amFirstAt(k,f){if(f!=null&&isFinite(f)&&f>0)return f;if(amSeen[k]==null){if(amSeenN>6000){amSeen={};amSeenN=0;}amSeen[k]=Math.round(Date.now()/1000);amSeenN++;}return amSeen[k];}
  function amSesOk(f){return !amSc.t0||(f!=null&&f>=amSc.t0-2);}
  function passes(s){
    var sf=amFirstAt('spot:'+s.call,s.first?s.first/1000:null);   // ★ observed always
    if(!spotsOn||!amScR(s.radios)||(amSc.t0&&!amSesOk(sf)))return false;
    if(!isCW&&fMode&&fMode.value!=='ALL'&&famOf(s.mode,FAMS)!==String(fMode.value).toUpperCase())return false;
    // ★★★ b101 the amateur map's BAND / MODE chips (each its own; ALL at the head — React Native's amFacets, __digiOff)
    if(bOff[spotBand(s)||'?'])return false;
    if(!isCW&&mOff[famOf(s.mode,FAMS)||'?'])return false;
    // ★ beta92 the radio filter: a station another radio heard is hidden; one with no radio (unknown) always shows
    if(fRadio&&fRadio.value&&s.radios&&s.radios.length&&s.radios.indexOf(fRadio.value)<0)return false;
    if(fBand&&fBand.value!=='ALL'&&spotBand(s)!==fBand.value)return false;
    var fa=fAge?fAge.value:'ALL';
    if(fa!=='ALL'&&!amSc.t0){
      var ms={'2m':120000,'5m':300000,'15m':900000,'30m':1800000,'1h':3600000,'3h':10800000,'24h':86400000,'7d':8*86400000,'30d':31*86400000}[fa]||Infinity;
      if(Date.now()-s.t>ms)return false;
    }
    return true;
  }
  /* ★★ V12 (2026-10-26): DIGITAL SPOTS ARE COLOURED BY MODE, NOT BAND (Stuart: "most of our users will be using one SDR at
   *  a time so only able to cover one band at a time") — the table in src/utils/digiModes.ts, shared with the web client.
   *  A dark rim keeps the pale fills readable, and on the GPU map each circle carries its mode's LETTER (colour is never
   *  the only cue). Bigger circles than the band dots were, so the letter fits. CW's map keeps its band colours. */
  var MODE_STYLE=${JSON.stringify(DIGI_MODE_STYLE).replace(/</g, '\\u003c')}, RIM=${JSON.stringify(DIGI_MARKER_RIM)};
  /* ★ A mode's FAMILY (src/utils/digiModes.ts digiModeFamily — PSK31 / PSK63 → PSK, Q65-60A → Q65): the colour and the
   *  filter both go by it, so PSK63 spots are PSK's purple and a PSK filter shows them. */
  var FAMS=${JSON.stringify(legendModes.map((m) => m.toUpperCase())).replace(/</g, '\\u003c')};
  function famOf(m,list){m=String(m||'').toUpperCase();if(/^QPSK[0-9]+$/.test(m)&&list.indexOf('PSK')>=0)m=m.slice(1);if(list.indexOf(m)>=0)return m;
    for(var i=0;i<list.length;i++){var k=list[i];if(m.indexOf(k+'-')===0||(m.indexOf(k)===0&&/^[0-9]+$/.test(m.slice(k.length))))return k;}return m;}
  function modeStyle(m){m=String(m||'').toUpperCase();if(MODE_STYLE[m])return MODE_STYLE[m];
    var f=famOf(m,Object.keys(MODE_STYLE));if(MODE_STYLE[f])return MODE_STYLE[f];
    return{colour:'#9E9E9E',ink:'#000000',letter:(m.match(/[A-Z0-9]/)||['?'])[0]};}
  function style(s){
    var ss=snrStyle(s.snr);
    if(!isCW){
      var ms=modeStyle(s.mode);
      return{radius:ss.r+2,fillColor:ms.colour,color:ss.glow?ms.colour:RIM,weight:ss.glow?2:1.2,opacity:0.9,fillOpacity:Math.max(0.8,ss.op),
             label:ms.letter,labelColor:ms.ink,labelSize:ss.r>=8?11:9};
    }
    var col=BAND_COLOUR[spotBand(s)]||'#aaaaaa';
    return{radius:ss.r,fillColor:col,color:ss.glow?col:'rgba(0,0,0,0.4)',weight:ss.glow?2:1,opacity:ss.glow?0.9:0.5,fillOpacity:ss.op};
  }
  // ★★ 12-14 the spot popup = the WEB's (digiMapPage): call / country / locator · km / mode · band · SNR / MHz / time /
  //   Heard N× · bands / First … / MESSAGES ›. Built when it OPENS (bindPopup(fn)), so the per-call tally is one pass over
  //   the spots for the one tapped station, never one per spot on every update.
  function tally(call){var n=0,first=0,bands={},order=[];
    for(var i=0;i<spots.length;i++){var o=spots[i];if(o.call!==call)continue;n++;var t=+o.t||0;if(t&&(!first||t<first))first=t;
      var b=spotBand(o);if(b&&!bands[b]){bands[b]=1;order.push(b);}}
    return{n:n,first:first,bands:order};}
  function utcFull(t){if(!t)return'';var ms=t>1e12?t:t*1000;var d=new Date(ms).toISOString();return d.slice(0,10)+' '+d.slice(11,16)+' UTC';}
  function popup(s){
    var hz=spotHz(s.freq);
    var band=spotBand(s);
    var L=function(txt,sz,a){return'<div style="margin-top:3px;font-size:'+(sz||14)+'px;color:rgba(110,225,110,'+(a||0.9)+');">'+txt+'</div>';};
    var tl=tally(s.call);
    var where=[];if(s.grid)where.push(esc(String(s.grid).slice(0,6)));if(s.distKm)where.push(Math.round(s.distKm)+' km');
    var what=[];if(s.mode)what.push(esc(s.mode));if(band)what.push(esc(band));if(s.snr!==undefined)what.push((s.snr>0?'+':'')+s.snr+' dB');
    if(s.wpm)what.push(Math.round(s.wpm)+' wpm');
    return'<div style="font-size:17px;font-weight:600;color:rgba(130,245,130,1);letter-spacing:1px;">'+esc(s.call)+'</div>'
    +(s.country?L(esc(s.country),14,0.92):'')
    +(where.length?L(where.join(' &middot; ')):'')
    +(what.length?L(what.join(' &middot; ')):'')
    +(hz?L((hz/1e6).toFixed(4)+' MHz'):'')
    +L(fmtSpotTime(s.t)+' UTC &bull; '+age(s.t),13,0.78)
    +(tl.n>1?L('Heard '+tl.n+'&times;'+(tl.bands.length?' &middot; '+tl.bands.map(esc).join(' '):''),13,0.78):'')
    +(tl.first?L('First '+utcFull(tl.first),13,0.72):'')
    // ★★ 12-14 the web popup's MESSAGES link (digiMapPage data-dmcall): the station's card with its messages, in React
    //   Native (amOpenStation). Shown only while the app says that card exists (body.amCardOk) — never a dead link.
    +'<a class="amMsgLink" href="#" data-amcall="'+esc(s.call)+'" style="display:none;margin-top:8px;padding:6px 0 2px;font-size:15px;font-weight:600;color:rgba(130,245,130,1);text-decoration:none;letter-spacing:1px;">MESSAGES \u203a</a>';
  }
  document.addEventListener('click',function(e){var a=e.target&&e.target.closest?e.target.closest('[data-amcall]'):null;if(!a)return;e.preventDefault();
    if(window.ReactNativeWebView)window.ReactNativeWebView.postMessage(JSON.stringify({t:'amStation',call:String(a.getAttribute('data-amcall')||'').slice(0,16)}));});
  function upsert(s){
    if(!passes(s))return;
    var k=key(s);
    if(markers[k]){markers[k]._s=s;markers[k].setStyle(style(s)).setLatLng([s.plat,s.plon]);if(markers[k].isPopupOpen&&markers[k].isPopupOpen())markers[k].setPopupContent(popup(s));}
    else{markers[k]=L.circleMarker([s.plat,s.plon],style(s));markers[k]._s=s;markers[k].bindPopup(function(l){return popup(l._s);},{maxWidth:300}).addTo(map);}
  }
  function updateCount(){cnt.textContent=Object.keys(markers).length;
    // ★★★ beta97 the LIST's rows (React Native): the spots the filters show, newest first
    pageRowsTell(function(){var all=spots.filter(function(s){return passes(s)&&!!markers[key(s)];});pageRowsN=all.length;return all.sort(function(a,b){return (b.t||0)-(a.t||0);}).slice(0,${clientMapRows()}).map(function(s){
      return {key:key(s),name:String(s.call||'').slice(0,16),second:[s.mode,spotBand(s),s.country,(typeof s.snr==='number'&&isFinite(s.snr))?(s.snr+' dB'):''].filter(Boolean).join(' \u00b7 ').slice(0,60),
        t:s.t||0,km:(s.distKm==null||!isFinite(s.distKm))?null:Math.round(s.distKm),mode:s.mode};});});}
  /* ★★ THE LETTER ON THE LEAFLET FALLBACK (2026-10-27, as the web client's drawMarkers): Leaflet's canvas circles carry
   *  no text, so with no GPU map the newest 200 shown spots get a small non-interactive letter above them — a mode is
   *  never told by colour alone, whichever renderer drew the map. Capped, because each is a DOM node on the phone
   *  doing the viewing; past 200 the legend and the colours carry it. Redrawn at most twice a second, never per spot. */
  var letters=[], lettersT=null;
  function drawLetters(){
    lettersT=null;
    letters.forEach(function(m){try{map.removeLayer(m);}catch(e){}});
    letters=[];
    if(isCW||window.__GL)return;
    var shown=spots.filter(function(s){return markers[key(s)]&&!clHid[key(s)];}).slice(0,200);
    shown.forEach(function(s){
      var ms=modeStyle(s.mode), ink=/^#[0-9a-fA-F]{3,8}$/.test(String(ms.ink))?ms.ink:'#000000';
      if(!ms.letter)return;
      letters.push(L.marker([s.plat,s.plon],{interactive:false,keyboard:false,icon:L.divIcon({className:'mkl',iconSize:[12,12],
        html:'<b style="color:'+ink+'">'+esc(ms.letter)+'</b>'})}).addTo(map));
    });
  }
  function queueLetters(){if(!isCW&&!window.__GL&&!lettersT)lettersT=setTimeout(drawLetters,500);}
  /* ★★★ 12-12 SPOT CLUSTERS (src/utils/digiMapShared.ts DIGI_CLUSTER_JS — the web's amateur map does the same; Stuart 12-12:
   *  10,870 spots packed solid zoomed out). Zoomed out, a spot inside a badge is taken off the map (kept in markers) and
   *  the badge shows the count; a tap zooms in. Recomputed at most every 0.4 s after spots arrive, and on a zoom. */
  var clHid={},clBadges=[],clBadgeBy={},clT=null,clZ=99;
  function clusterPass(){
    clT=null;
    var shown=spots.filter(function(s){return !!markers[key(s)];});
    clZ=map.getZoom();
    var cl=digiCluster(shown.map(function(s){return{lat:s.plat,lon:s.plon,t:s.t};}),clZ),nh={};
    shown.forEach(function(s,i){var k=key(s),inB=cl.of[i]>=0&&cl.heads[cl.of[i]].n>1;
      if(inB){nh[k]=1;if(!clHid[k]){try{map.removeLayer(markers[k]);}catch(e){}}}
      else if(clHid[k]){try{markers[k].addTo(map);}catch(e){}}});
    clHid=nh;
    // ★★ 12-14 a badge that is unchanged (same place, same count) is KEPT, not re-made — re-making every badge on every
    //   new spot made the whole map flash (Stuart's Mac). Only the ones that moved or changed count are swapped.
    var nb={};
    cl.heads.forEach(function(h){if(h.n<2)return;
      var bk=h.lat.toFixed(4)+','+h.lon.toFixed(4)+','+h.n;
      if(clBadgeBy[bk]){nb[bk]=clBadgeBy[bk];delete clBadgeBy[bk];return;}
      nb[bk]=L.circleMarker([h.lat,h.lon],digiClusterStyle(h.n)).addTo(map).on('click',function(){digiClusterZoomIn(map,h);});});
    Object.keys(clBadgeBy).forEach(function(bk){try{map.removeLayer(clBadgeBy[bk]);}catch(e){}});
    clBadgeBy=nb;clBadges=Object.keys(nb).map(function(bk){return nb[bk];});
  }
  function queueCluster(){if(!clT)clT=setTimeout(clusterPass,400);}
  try{map.on('zoomend',function(){var z=map.getZoom();if(z!==clZ&&(z<DIGI_CLUSTER_ZOOM||clZ<DIGI_CLUSTER_ZOOM))clusterPass();});}catch(e){}
  /* ★★★ 12-14 INCREMENTAL (Stuart's recording: every few seconds the whole map turned into a flood of unclustered spots for
   *  0.4 s, then clustered again). It removed EVERY marker and re-added them all unclustered, the cluster pass 0.4 s behind
   *  — every 30 s and on every push from the app. Now a marker that still passes stays as it is (hidden in its badge or
   *  not), only those the filters now drop go, and the clusters are worked out in the same step. */
  function rebuild(){
    var want={};
    spots.forEach(function(s){if(passes(s))want[key(s)]=1;});
    Object.keys(markers).forEach(function(k){if(want[k])return;try{map.removeLayer(markers[k]);}catch(e){}delete markers[k];delete clHid[k];});
    spots.forEach(function(s){upsert(s);});
    updateCount();
    queueLetters();
    clusterPass();
    if(statsOpen)updateStats();
    if(digiFit)digiFit.poke();
    dQueue();
  }
  [fMode,fBand,fAge,fRadio].forEach(function(el){if(el)el.onchange=rebuild;});
  /* ★★ beta92 THE RADIO FILTER's choices, pushed by React Native (logRadio.ts logRadioChoices — two or more radios, or
   *  none: the select hides and shows everything). The pick survives a push while that radio is still offered. */
  window.__radiosPush=function(json){try{var a=JSON.parse(json);if(!fRadio)return;
    var keep=fRadio.value||'';
    var ok=Array.isArray(a)?a.filter(function(r){return r&&/^[0-9a-z]{1,16}$/.test(String(r.id||''));}).slice(0,32):[];
    if(ok.length<2){fRadio.hidden=true;fRadio.innerHTML='';if(keep)rebuild();return;}
    fRadio.innerHTML='<option value="">All radios</option>'+ok.map(function(r){return '<option value="'+esc(r.id)+'">'+esc(String(r.name||r.id).slice(0,60))+'</option>';}).join('');
    fRadio.value=ok.some(function(r){return r.id===keep;})?keep:'';
    fRadio.hidden=false;
    if(fRadio.value!==keep)rebuild();}catch(e){console.error('radios push',e);}};
  if(window.__pendingRadios){window.__radiosPush(window.__pendingRadios);window.__pendingRadios=null;}
  // ★ beta90 the server's window follows the age filter (React Native asks the station store for it)
  if(fAge&&STORE_WIN)fAge.addEventListener('change',function(){var v=fAge.value;
    var w=v==='ALL'?'all':(v==='24h'||v==='7d'||v==='30d')?v:'1h';
    if(window.ReactNativeWebView)window.ReactNativeWebView.postMessage(JSON.stringify({t:'digiWindow',w:w}));});
  /* ★★★ V12 beta90 APRS ON THE DIGI MODES MAP (Stuart, 2026-11-21: "aprs map gets combined with the rest of the
   *  digispots"): the APRS box's stations, pushed by React Native (__aprsPush) — each its own symbol (tracks.ts aprsIcon,
   *  our SVG, checked again here), its track, its card — toggled by the APRS key in the filter row. */
  var aprsGroup=L.layerGroup().addTo(map),aprsPts=[],aprsOn=true,aprsWant=null;
  function aprsSvgOk(v){v=String(v||'');return v.length<4000&&/^<svg [^]*<.svg>$/.test(v)&&!/<scr[i]pt|<foreignObject|[\\s]on[\\w]+[\\s]*=|javascript:|href[\\s]*=/i.test(v)?v:'';}
  function aprsDraw(){
    aprsGroup.clearLayers();
    var aIn=aprsPts.filter(function(a){var f=amFirstAt('aprs:'+a.key,null);return amSc.t0?amSesOk(f):amKeep(a.age,amWin());});   // ★★★ beta96 the scope
    if(!aprsOn)return;
    aIn.forEach(function(a){   // ★★ beta96 stage 7 the HEARD IN window, as the spots
      if(a.trail&&a.trail.length>=2)L.polyline(a.trail,{color:'#88CCEE',weight:1.5,opacity:0.7}).addTo(aprsGroup);
      var svg=aprsSvgOk(a.svg);
      // ★★ beta92 the symbol at 28 px (src/utils/aprsSymbols.ts), its callsign under it from zoom 8 (aprsLabels)
      var m=svg?L.marker([a.lat,a.lon],{icon:L.divIcon({html:'<div class="apk">'+svg+'<span class="apl">'+esc(a.call)+'</span></div>',className:'',iconSize:[28,28],iconAnchor:[14,14],popupAnchor:[0,-13]})})
               :L.circleMarker([a.lat,a.lon],{radius:9,color:RIM,weight:1.5,fillColor:'#88CCEE',fillOpacity:0.95,label:'A',labelColor:'#000000'});
      m.addTo(aprsGroup).bindPopup('<div style="font-size:14px;color:#88CCEE;letter-spacing:1px;">'+esc(a.call)+'</div>'
        +'<div style="margin-top:4px;font-size:12px;color:rgba(136,204,238,0.75);">'+esc(a.symName||'APRS')+(a.km!=null?' &bull; '+Math.round(a.km)+' km':'')+'</div>'
        +(a.wx?'<div style="margin-top:3px;font-size:12px;color:rgba(136,204,238,0.75);">Weather: '+esc(a.wx)+'</div>':'')
        +(a.comment?'<div style="margin-top:3px;font-size:12px;color:rgba(136,204,238,0.6);">'+esc(a.comment)+'</div>':'')
        +(a.heard?'<div style="margin-top:3px;font-size:12px;color:rgba(136,204,238,0.75);">'+esc(a.heard)+(a.stored?' &bull; remembered':'')+'</div>':''),{maxWidth:220});   // ★★ b101 "HF 10147.6 kHz · via F1ZXR-3"
    });
    if(aprsWant){var f=aprsPts.find(function(x){return x.key===aprsWant||x.call===aprsWant;});if(f){aprsWant=null;if(digiFit)digiFit.pause();map.setView([f.lat,f.lon],9);}}
    if(digiFit)digiFit.poke();
    if(typeof dQueue==='function')dQueue();
  }
  window.__aprsPush=function(json,focus){try{var a=JSON.parse(json);if(!Array.isArray(a))return;
    aprsPts=a.filter(function(x){return x&&isFinite(Number(x.lat))&&isFinite(Number(x.lon));}).slice(0,${clientMapRows()}).map(function(x){
      return {key:String(x.key||'').slice(0,40),call:String(x.call||'').slice(0,40),lat:Math.max(-90,Math.min(90,Number(x.lat))),lon:Math.max(-180,Math.min(180,Number(x.lon))),
        symName:String(x.symName||'').slice(0,40),comment:String(x.comment||'').slice(0,120),wx:String(x.wx||'').slice(0,120),km:x.km==null?null:Number(x.km),svg:x.svg,
        band:String(x.band||'').slice(0,24),heard:String(x.heard||'').slice(0,80),stored:x.stored===true,
        age:isFinite(Number(x.age))?Number(x.age):1e9,count:Math.max(0,Number(x.count)||0),
        trail:Array.isArray(x.trail)?x.trail.filter(function(p){return Array.isArray(p)&&isFinite(Number(p[0]))&&isFinite(Number(p[1]));}).slice(-200):[]};});
    if(focus){aprsWant=String(focus).slice(0,40);aprsOn=true;}
    aprsDraw();}catch(e){console.error('aprs push',e);}};
  /* ★★★ beta96 STAGE 7 THE AMATEUR MAP (src/utils/amateurMap.ts AMATEUR_JS): MESH (MeshCore / Meshtastic, ISM's live report
   *  and the server's remembered nodes) and BEACONS (NCDXF), pushed by React Native (__amPush); every layer follows the
   *  HEARD IN window (the age keys — Stuart's rule: background decoding's and every listener's alike); the LIVE layer's key
   *  (what this receiver decodes now) carries the red dot. */
  ${kind === 'digi' ? AMATEUR_JS : ''}
  var meshGroup=L.layerGroup().addTo(map),bcnGroup=L.layerGroup().addTo(map),amMesh=[],amBcn=[],amLive='',meshOn=true,bcnOn=true;
  amRouteBind();   // ★★ beta96 a tap on the empty map clears a mesh route
  function amWin(){var v=fAge?String(fAge.value):'ALL';return v==='ALL'?'all':v;}
  function amDraw(){
    // ★★★ beta96 the scope (amSc): another radio's remembered node hidden when OTHER RADIOS is off; THIS SESSION by first heard
    var nowS=Math.round(Date.now()/1000),w0=amSc.t0?'ALL':amWin();
    var mL=amMesh.filter(function(x){var f=amFirstAt(x.key,x.fa!=null?nowS-x.fa:null);return amScR(x.radios)&&(!amSc.t0||amSesOk(f));});
    var bL=amBcn.filter(function(x){var f=amFirstAt(x.key,null);return !amSc.t0||amSesOk(f);});
    var mIn=meshOn?amDrawMesh(meshGroup,mL,w0,amLive==='mesh'):(meshGroup.clearLayers(),[]);
    var bIn=bcnOn?amDrawBeacons(bcnGroup,bL,w0,amLive==='beacons',(RX_LAT||RX_LON)?{lat:RX_LAT,lon:RX_LON}:null):(bcnGroup.clearLayers(),[]);
    var nm=mL.filter(function(x){return amKeep(x.age,w0);}).length,nb=bL.filter(function(x){return amKeep(x.age,w0);}).length;
    if(digiFit)digiFit.poke();
  }
  window.__amPush=function(json){try{var o=JSON.parse(json);if(!o||typeof o!=='object')return;
    var okp=function(x){return x&&isFinite(Number(x.lat))&&isFinite(Number(x.lon));};
    amMesh=(Array.isArray(o.mesh)?o.mesh:[]).filter(okp).slice(0,1000).map(function(x){return amMeshExtra(x,{key:String(x.key||'').slice(0,48),name:String(x.name||'?').slice(0,40),
      net:x.net==='MeshCore'?'MeshCore':'Meshtastic',lat:Math.max(-90,Math.min(90,Number(x.lat))),lon:Math.max(-180,Math.min(180,Number(x.lon))),age:Math.max(0,Number(x.age)||0),
      approx:!!x.approx,what:String(x.what||'').slice(0,40),live:!!x.live,   // ★★ beta96 + dist, route (amMeshExtra)
      radios:Array.isArray(x.radios)?x.radios.slice(0,8).map(String):undefined,fa:x.fa==null||!isFinite(Number(x.fa))?null:Number(x.fa)});});
    amBcn=(Array.isArray(o.beacons)?o.beacons:[]).filter(okp).slice(0,18).map(function(x){return {key:String(x.key||'').slice(0,20),call:String(x.call||'').slice(0,12),
      where:String(x.where||'').slice(0,60),lat:Math.max(-90,Math.min(90,Number(x.lat))),lon:Math.max(-180,Math.min(180,Number(x.lon))),age:Math.max(0,Number(x.age)||0),
      bands:Array.isArray(x.bands)?x.bands.slice(0,5).map(function(b){return String(b).slice(0,8);}):[],best:Math.max(0,Math.min(4,Math.round(Number(x.best)||0)))};});
    amLive=['spots','aprs','mesh','beacons'].indexOf(o.live)>=0?o.live:'';
    amDraw();aprsDraw();}catch(e){console.error('amateur push',e);}};
  if(fAge)fAge.addEventListener('change',function(){aprsDraw();amDraw();});
  if(window.__pendingAm){window.__amPush(window.__pendingAm);window.__pendingAm=null;}
  /* ★★★ beta96 the scope and SHOW from React Native (beta97: the cards' SOURCES and LAYERS): the page draws through them */
  window.__amScope=function(json){try{var o=JSON.parse(json);if(!o||typeof o!=='object')return;
    amSc={mine:String(o.mine||'').slice(0,16),others:o.others!==false,t0:Number(o.t0)||0};
    if(o.show&&typeof o.show==='object'){rnShow=true;spotsOn=o.show.spots!==false;aprsOn=o.show.aprs!==false;meshOn=o.show.mesh!==false;bcnOn=o.show.beacons!==false;}
    if(fRadio&&amSc.mine&&!amSc.others){fRadio.value='';fRadio.hidden=true;}
    rebuild();aprsDraw();amDraw();}catch(e){console.error('amateur scope',e);}};
  if(window.__pendingAmScope){window.__amScope(window.__pendingAmScope);window.__pendingAmScope=null;}
  /* ★★★ beta96 maps2 THE LIST's ROWS (TrackLiveList, React Native, over this page — amateurMap.ts amListRows): a row CENTRES its
   *  station and opens its card. Keys: 'spot:' + this page's key(s), 'aprs:' + the station's key, 'mesh:…' / 'bcn:…' (AM_MK).
   *  A layer switched off is switched back on (the person asked to see that station). */
  window.__amFocus=function(k){try{k=String(k||'').slice(0,120);if(digiFit)digiFit.pause();
    var go=function(lat,lon,m,z){map.flyTo([lat,lon],Math.max(map.getZoom(),z),{animate:true,duration:0.8});if(m&&m.openPopup)setTimeout(function(){try{m.openPopup();}catch(e){}},850);};
    if(k.indexOf('spot:')===0){var sk=k.slice(5),s=byKey[sk];if(s)go(s.plat,s.plon,markers[sk],5);return;}
    if(k.indexOf('aprs:')===0){aprsWant=k.slice(5);aprsOn=true;aprsDraw();return;}
    if(k.indexOf('mesh:')===0){if(!meshOn){meshOn=true;amDraw();}var n=amMesh.find(function(x){return x.key===k;});if(n)go(n.lat,n.lon,AM_MK[k],9);return;}
    if(k.indexOf('bcn:')===0){if(!bcnOn){bcnOn=true;amDraw();}var b=amBcn.find(function(x){return x.key===k;});if(b)go(b.lat,b.lon,AM_MK[k],4);return;}
  }catch(e){console.error('amateur focus',e);}};
  /* ★ the list's footprint (0 × 0 = none): the summary strip, the toast and the scale stand clear of it (CSS: body.amL) */
  window.__amListWH=function(w,h,x){var b=document.body,on=Number(w)>0&&Number(h)>0;b.classList.toggle('amL',on);
    b.style.setProperty('--amH',(on?Math.round(Number(h)):0)+'px');b.style.setProperty('--amX',(on?Math.round(Number(x)||0):0)+'px');};
  function aprsLabels(){try{document.body.classList.toggle('aprsLb',map.getZoom()>=8);}catch(e){}}
  map.on('zoomend',aprsLabels);aprsLabels();
  /* ★★ beta92 THE FIT KEY (Stuart 11-23: "spots map could do with the auto fit button too") — the AIS / APRS maps' FIT,
   *  in the same place: every station the filters SHOW (a spot with a marker — mode, band, age, radio — and the APRS
   *  stations while their key is on), padded, never past zoom DIGI_FIT_MAX_ZOOM. src/utils/digiMapShared.ts DIGI_FIT_JS. */
  ${DIGI_FIT_JS}
  ${DIGI_CLUSTER_JS}
  /* ★★★ beta92 …and AUTO, as the ADS-B map's (src/utils/mapAutoFit.ts): it glides to every station shown AND the receiver
   *  (Stuart 11-23: "include the receiver"), keeps doing so as stations come and go, pauses when the map is moved by
   *  hand; the FIT key is its AUTO key. Never past DIGI_FIT_MAX_ZOOM. */
  digiFit=window.VibeAutoFit?VibeAutoFit.attach(map,{
    points:function(){return digiShownPoints(spots,function(s){return !!markers[key(s)];},aprsPts.filter(function(a){return amKeep(a.age,amWin());}),aprsOn)
      .concat(meshOn?amMesh.filter(function(x){return amKeep(x.age,amWin());}).map(function(x){return [x.lat,x.lon];}):[])
      .concat(bcnOn?amBcn.filter(function(x){return amKeep(x.age,amWin());}).map(function(x){return [x.lat,x.lon];}):[]);},
    receiver:function(){return (RX_LAT||RX_LON)?{lat:RX_LAT,lon:RX_LON}:null;},
    button:null,what:'station shown',maxZoom:${DIGI_FIT_MAX_ZOOM}}):null;   // ★★★ beta97 its AUTO / FIT are MAP CONTROLS' (no key in the page)
  /* ★★★ beta97 THE CARDS (every spots map): AUTO / FIT = the shared auto fit; a LIST row centres its station; MODE / BAND / RADIO /
   *  the window from MAP CONTROLS (plain values: __digiSet) */
  window.__mapAuto={state:function(){return digiFit?digiFit.state():{on:false,paused:false};},
    toggle:function(){if(!digiFit)return;var st=digiFit.state();if(st.on&&st.paused)digiFit.resume();else digiFit.set(!st.on);},
    fit:function(){if(digiFit)digiFit.fitNow();}};
  window.__pageFocus=function(k){k=String(k||'');var m=markers[k];if(!m)return;if(digiFit)digiFit.pause();
    map.flyTo(m.getLatLng(),Math.max(map.getZoom(),5),{animate:true,duration:0.8});setTimeout(function(){try{m.openPopup();}catch(e){}},850);};
  window.__digiSet=function(k,v){v=String(v==null?'':v).slice(0,20);if(k==='mode')fMode.value=v||'ALL';else if(k==='band')fBand.value=v||'ALL';else if(k==='radio')fRadio.value=v;
    else if(k==='age'){fAge.value=v||'ALL';fAge.fire();}else return;rebuild();if(typeof amDraw==='function'){aprsDraw();amDraw();}dQueue();};
  window.__digiOff=function(j){try{var o=JSON.parse(j)||{};bOff={};mOff={};
    (Array.isArray(o.band)?o.band:[]).slice(0,64).forEach(function(b){bOff[String(b).slice(0,12)]=1;});
    (Array.isArray(o.mode)?o.mode:[]).slice(0,64).forEach(function(m){mOff[String(m).slice(0,16).toUpperCase()]=1;});
    rebuild();if(typeof amDraw==='function'){aprsDraw();amDraw();}dQueue();}catch(e){console.error('digi off',e);}};
  if(window.__pendingDigiOff){window.__digiOff(window.__pendingDigiOff);window.__pendingDigiOff=null;}
  setTimeout(dQueue,300);
  if(window.__pendingAprs){window.__aprsPush(window.__pendingAprs[0],window.__pendingAprs[1]);window.__pendingAprs=null;}
  /* ★★ beta90 a caller's OVERLAY (openDigiModesMap's — a satellite pass: its ground track, footprint and points), already
   *  cleaned by digiMapShared.ts digiOverlayClean; numbers and short labels only, checked again here. */
  var ovGroup=L.layerGroup().addTo(map);
  window.__digiOverlay=function(json){try{ovGroup.clearLayers();dOverlay=null;dQueue();var o=JSON.parse(json);if(!o||typeof o!=='object')return;
    var c=/^#[0-9a-fA-F]{3}([0-9a-fA-F]{3})?$/.test(String(o.colour||''))?String(o.colour):'#88CCEE';
    dOverlay={label:String(o.label||'OVERLAY').slice(0,24),colour:c};
    var ok=function(p){return Array.isArray(p)&&isFinite(Number(p[0]))&&isFinite(Number(p[1]));};
    (Array.isArray(o.lines)?o.lines:[]).slice(0,16).forEach(function(l){var pts=(Array.isArray(l)?l:[]).filter(ok).slice(0,2000);if(pts.length>=2)L.polyline(pts,{color:c,weight:2,opacity:0.85}).addTo(ovGroup);});
    (Array.isArray(o.circles)?o.circles:[]).slice(0,16).forEach(function(k){if(k&&isFinite(Number(k.lat))&&isFinite(Number(k.lon))&&isFinite(Number(k.km)))
      L.circle([Number(k.lat),Number(k.lon)],{radius:Math.max(0,Math.min(20000,Number(k.km)))*1000,color:c,weight:1.5,fill:true,fillColor:c,fillOpacity:0.08}).addTo(ovGroup);});
    (Array.isArray(o.points)?o.points:[]).slice(0,${clientMapRows()}).forEach(function(p){if(p&&isFinite(Number(p.lat))&&isFinite(Number(p.lon)))
      L.circleMarker([Number(p.lat),Number(p.lon)],{radius:6,color:RIM,weight:1.2,fillColor:c,fillOpacity:0.95}).addTo(ovGroup).bindPopup('<div style="font-size:13px;color:'+c+'">'+esc(String(p.label||'').slice(0,32))+'</div>');});
  }catch(e){console.error('digi overlay',e);}};
  if(window.__pendingOverlay!=null){window.__digiOverlay(window.__pendingOverlay);window.__pendingOverlay=null;}
  setInterval(rebuild,30000); // age filter refresh + prune display

  // ── stats sheet (skin lsvSmapStats) ──
  var statsOpen=false;
  var stSheet=document.getElementById('stsheet');
  function barRow(label,n,max){
    return'<div class="st-row"><span>'+esc(label)+'</span><span class="st-val">'+esc(n)+'</span></div>'
    +'<div class="st-bar"><div class="st-bf" style="width:'+Math.round(n/max*100)+'%"></div></div>';
  }
  function setH(id,v){var e=document.getElementById(id);if(e)e.innerHTML=v||'';}
  function setT(id,v){var e=document.getElementById(id);if(e)e.textContent=v||'';}
  function updateStats(){
    var vis=spots.filter(passes);
    if(!vis.length){
      setT('s-close','—');setT('s-far','—');setT('s-close-sub','');setT('s-far-sub','');
      setH('s-countries','<div style="font-size:11px;color:rgba(80,200,80,0.35)">No data</div>');
      setH('s-bands','');if(!isCW)setH('s-modes','');
      return;
    }
    function callSub(s){return(s.call||'')+(s.country?' \\u2022 '+abbr(s.country):'')+(s.mode&&!isCW?' \\u2022 '+s.mode:'');}
    var wd=vis.filter(function(s){return s.distKm>0;});
    if(wd.length){
      wd.sort(function(a,b){return a.distKm-b.distKm;});
      var cl=wd[0],fa=wd[wd.length-1];
      setT('s-close',Math.round(cl.distKm)+' km');setT('s-close-sub',callSub(cl));
      setT('s-far',Math.round(fa.distKm)+' km');setT('s-far-sub',callSub(fa));
    }else{
      setT('s-close','—');setT('s-far','—');setT('s-close-sub','');setT('s-far-sub','');
    }
    var cm={};vis.forEach(function(s){var c=abbr(s.country)||'Unknown';cm[c]=(cm[c]||0)+1;});
    var ct=Object.keys(cm).sort(function(a,b){return cm[b]-cm[a];}).slice(0,3);
    setH('s-countries',ct.length?ct.map(function(c,i){return barRow((i+1)+'. '+c,cm[c],cm[ct[0]]);}).join(''):'<div style="font-size:11px;color:rgba(80,200,80,0.35)">No country data</div>');
    var bm={};vis.forEach(function(s){var b=spotBand(s)||'?';bm[b]=(bm[b]||0)+1;});
    var bx=Math.max.apply(null,Object.keys(bm).map(function(b){return bm[b];}).concat([1]));
    setH('s-bands',BAND_ORDER.filter(function(b){return bm[b];}).map(function(b){return barRow(b,bm[b],bx);}).join('')||'&mdash;');
    if(!isCW){
      var mm={};vis.forEach(function(s){var m=(s.mode||'?').toUpperCase();mm[m]=(mm[m]||0)+1;});
      var mx=Math.max.apply(null,Object.keys(mm).map(function(m){return mm[m];}).concat([1]));
      setH('s-modes',Object.keys(mm).sort(function(a,b){return mm[b]-mm[a];}).map(function(m){return barRow(m,mm[m],mx);}).join('')||'&mdash;');
    }
  }
  if(stSheet){
  document.getElementById('statsbtn').addEventListener('click',function(e){
    e.stopPropagation();
    statsOpen=!statsOpen;
    stSheet.classList.toggle('open',statsOpen);
    if(statsOpen)updateStats();
  });
  document.getElementById('stclose').addEventListener('click',function(e){
    e.stopPropagation();statsOpen=false;stSheet.classList.remove('open');
  });
  stSheet.addEventListener('touchstart',function(e){e.stopPropagation();},{passive:true});
  stSheet.addEventListener('touchmove',function(e){e.stopPropagation();},{passive:true});
  }

  /* ★★★ beta92 THE DIGI MODES MAP's STATS / LEGEND / SUMMARY — src/utils/digiMapStats.ts, the web's own code (the numbers
   *  AND the words), over the stations the filters SHOW. The KEY (the legend panel) opens from MAP CONTROLS (__digiKey); the numbers go to the STATS card (amStatsTell);
   *  the store's counts come in as __digiTotals; redrawn at most every 0.4 s, never per spot. */
  ${kind === 'digi' ? DIGI_STATS_JS : ''}
  var dPan={stats:false,summary:false,legend:false},dTot=null,dT=null,dOverlay=null;
  var dEls={stats:document.getElementById('dstats'),legend:document.getElementById('dleg'),summary:document.getElementById('dsum')};
  var DWIN=${JSON.stringify(DIGI_WINDOWS.map((w) => ({ id: w.id, words: w.words })))};
  var APRS_LEG=${kind === 'digi' ? JSON.stringify(APRS_LEGEND.map((r) => ({ svg: aprsLegendIcon(r, 16).html, words: r.words }))).replace(/</g, '\\u003c') : '[]'};
  var FAMALL=FAMS.concat(Object.keys(MODE_STYLE).map(function(k){return k.toUpperCase();}).filter(function(k){return FAMS.indexOf(k)<0;}));
  var MODES_LEG=FAMS.map(function(m){var st=modeStyle(m);return {m:m,colour:st.colour,ink:st.ink,letter:st.letter};});
  function dWide(){document.body.classList.toggle('dwide',window.innerWidth>=${DIGI_WIDE_PX});}
  function dWinWords(){var v=fAge?String(fAge.value).toLowerCase():'';for(var i=0;i<DWIN.length;i++)if(DWIN[i].id===v)return DWIN[i].words;return '';}
  function dItems(){return spots.filter(passes).map(function(s){return {call:s.call,grid:s.grid||'',country:s.country,band:spotBand(s)||'',mode:s.mode,
    fam:famOf(s.mode,FAMALL),snr:(typeof s.snr==='number'&&isFinite(s.snr))?s.snr:null,km:(s.distKm==null||!isFinite(s.distKm))?null:Math.round(s.distKm),
    lat:s.lat,lon:s.lon,t:s.t};});}
  function dLayout(){
    if(isCW||!dEls.legend)return;
    dWide();
    ['stats','legend','summary'].forEach(function(k){if(dEls[k])dEls[k].classList.toggle('on',!!dPan[k]);});
    document.body.classList.toggle('dstOn',!!dPan.stats&&!!dEls.stats);
    document.body.classList.toggle('dsumOn',!!dPan.summary&&!!dEls.summary);
    document.body.style.setProperty('--dsh',(dPan.summary&&dEls.summary?dEls.summary.offsetHeight+12:0)+'px');
  }
  /* ★★★ beta97 THE CARDS' STATS: the same numbers (digiStats), handed to React Native's STATS card — never a panel here */
  var amStatsSig='';
  function amStatsTell(st,ak){try{var it=function(x){return x?{call:x.call,band:x.band,mode:x.mode,km:x.km,country:x.country,t:x.t}:null;};
    var o={t:'amStats',n:st.n,nCountries:st.nCountries,nBands:st.nBands,closest:it(st.closest),farthest:it(st.farthest),latest:it(st.latest),rarest:st.rarest,
      modes:st.modes.slice(0,8),bands:st.bands.slice(0,10),countries:st.countries.slice(0,8),bearing:st.bearing,aprs:ak.length?{call:ak[0].call,km:Math.round(ak[0].km)}:null,aprsN:aprsPts.length};
    var sig=JSON.stringify(o);if(sig===amStatsSig)return;amStatsSig=sig;if(window.ReactNativeWebView)window.ReactNativeWebView.postMessage(sig);}catch(e){}}
  function dRender(){
    dT=null;
    if(isCW||!dEls.legend)return;
    try{
      var st=digiStats(dItems(),(RX_LAT||RX_LON)?{lat:RX_LAT,lon:RX_LON}:null);
      var ak=aprsOn?aprsPts.filter(function(a){return a.km!=null&&isFinite(a.km);}).sort(function(a,b){return b.km-a.km;}):[];
      amStatsTell(st,ak);
      var t=dTot||{}, pick=fRadio&&!fRadio.hidden?fRadio.value:'', u=t.unplaced||{};
      var un=pick?((u.by&&u.by[pick])||0)+(u.none||0):(u.all||0);
      var pan=digiStatsHtml(st,{modes:MODES_LEG,modeColour:function(m){return modeStyle(m).colour;},
        rx:(RX_LAT||RX_LON)?RX_SVG.replace('width="22" height="22"','width="12" height="12"'):'',
        aprs:{n:aprsPts.length,on:aprsOn&&aprsPts.length>0,far:ak.length?{km:Math.round(ak[0].km),call:ak[0].call}:null,leg:APRS_LEG,only:false,newest:'',today:digiAprsToday(aprsPts,Date.now())},
        svgOk:aprsSvgOk,overlay:dOverlay,
        tot:{srvOk:!!t.srvOk,winWords:dWinWords(),drawn:t.drawn||0,total:t.total||0,trunc:!!t.trunc,unplaced:un,
             decodesToday:typeof t.decodesToday==='number'?t.decodesToday:-1,falseToday:t.falseToday||0,notKeptToday:t.notKeptToday||0,spotsSent:t.spotsSent||0,radioOnly:!!pick}});
      if(dEls.stats)dEls.stats.querySelector('.dc').innerHTML=pan.stats;
      dEls.legend.querySelector('.dc').innerHTML=pan.legend;
      if(dEls.summary)dEls.summary.querySelector('.dc').innerHTML=pan.summary;
    }catch(e){console.error('digi stats',e);}
    dLayout();
  }
  function dQueue(){if(!isCW&&!dT)dT=setTimeout(dRender,400);}
  /* ★★★ beta97 the KEY (MAP CONTROLS → KEY) opens the legend panel — the digi map's own key */
  if(KIND==='digi')window.__digiKey=function(on){dPan={stats:false,summary:false,legend:!!on};dRender();};
  window.__digiTotals=function(json){try{dTot=JSON.parse(json);}catch(e){dTot=null;}dQueue();};
  /* the time window (MAP CONTROLS → TIME): the age filter follows (the server's answer comes in through the spots) */
  window.__digiWin=function(w){if(!fAge)return;var v=String(w)==='all'?'ALL':String(w);
    for(var i=0;i<fAge.options.length;i++)if(fAge.options[i].value===v){if(fAge.value!==v){fAge.value=v;rebuild();if(typeof amDraw==='function'){aprsDraw();amDraw();}}return;}};
  if(!isCW){
    Object.keys(dEls).forEach(function(k){var el=dEls[k];if(!el)return;
      el.addEventListener('touchstart',function(e){e.stopPropagation();},{passive:true});
      el.addEventListener('touchmove',function(e){e.stopPropagation();},{passive:true});});

    window.addEventListener('resize',function(){dWide();dQueue();});
    dWide();
  }

  /* ★★ SPREAD ACROSS THE SQUARE (as the web map's placeIn, Stuart 2026-11-22: "too neat and gridlike"): a 4-character
   *  locator is a 2-degree by 1-degree square, so every station in it stacked on its centre. Each is drawn at a point
   *  inside its own square fixed by its callsign; distances and stats stay on the centre. 6 characters: drawn as given. */
  function placeIn(g,c,lat,lon){
    if(g.length!==4)return[lat,lon];
    var h=2166136261;
    for(var i=0;i<c.length;i++){h^=c.charCodeAt(i);h=Math.imul(h,16777619)>>>0;}
    var u=(h&0xffff)/65536,v=(h>>>16)/65536;
    return[lat+(v-0.5)*0.9,lon+(u-0.5)*1.8];
  }
  function norm(d,cw){
    var lat=d.latitude, lon=d.longitude;
    // On-device FT8 spots (Local/Kiwi) carry a Maidenhead grid instead of lat/lon.
    if((lat==null||lon==null)&&d.grid){var ll=gridLL(d.grid);if(ll){lat=ll.lat;lon=ll.lon;}}
    if(lat==null||lon==null)return null;
    var pp=placeIn(String(d.grid||''),String(cw?(d.dx_call||''):(d.callsign||'')),lat,lon);
    return{
      lat:lat, lon:lon, plat:pp[0], plon:pp[1], grid:String(d.grid||'').slice(0,8),
      mode:cw?'CW':String(d.mode||'').toUpperCase(),
      band:String(d.band||''),
      call:String(cw?(d.dx_call||''):(d.callsign||'')),
      snr:typeof d.snr==='number'?d.snr:undefined,
      wpm:typeof d.wpm==='number'?d.wpm:undefined,
      freq:d.frequency, country:String(d.country||''),
      distKm:(function(){var v=parseFloat(d.distance_km);return isNaN(v)?(lat!=null?distKm(lat,lon):0):v;})(),
      t:(function(ts){var x=new Date(ts).getTime();return isNaN(x)?Date.now():x;})(cw?d.time:d.timestamp),
      first:typeof d.first==='number'&&isFinite(d.first)?d.first:0,
      radios:Array.isArray(d.radios)?d.radios.slice(0,8).map(String).filter(function(x){return /^[0-9a-z]{1,16}$/.test(x);}):[]
    };
  }
  /* ★ THE PILL IS A WAY TO THE SPOT (Stuart, 2026-09-28: it showed a hand cursor and did nothing, as the
   *  HFDL one did). Tapping it flies to the newest spot and opens its card, as a tap on the circle would. */
  var lastSpot=null;
  toast.addEventListener('click',function(){
    if(!lastSpot)return;
    var m=markers[key(lastSpot)];
    try{
      map.flyTo([lastSpot.plat,lastSpot.plon],Math.max(map.getZoom(),4),{animate:true,duration:0.8});
      if(m&&m.openPopup)m.openPopup();
    }catch(e){console.error('spots: could not show the spot from the pill',e);}
  });
  function showSpotToast(s){
    var band=spotBand(s)||'';
    if(!s.call)return;
    lastSpot=s;
    // ★ In a span, so it ellipsises inside the lane that clears the zoom stack (see #toast).
    toast.textContent='';
    var tx=document.createElement('span');tx.className='tx';
    tx.textContent=s.call+(s.mode?' '+s.mode:'')+(band?' '+band:'');
    toast.appendChild(tx);
    toast.classList.add('on');
    clearTimeout(toast._tid);
    toast._tid=setTimeout(function(){toast.classList.remove('on');},3000);
  }
  function ingest(d){
    var s=norm(d||{},isCW);
    if(!s)return;
    var k=key(s), old=byKey[k];
    if(old){var i=spots.indexOf(old);if(i>=0)spots.splice(i,1);}
    byKey[k]=s;
    spots.unshift(s);
    upsert(s);
    updateCount();
    queueLetters();
    queueCluster();
    // ★★ 12-14 no newest-spot pill: the web's amateur map has none (Stuart: "a weird popup in the middle of the screen")
    if(statsOpen)updateStats();
    dQueue();
  }
  function connect(){
    // Server validates this UUID against the registered /connection session —
    // random IDs are rejected with 400 before upgrade.
    var ws=new WebSocket(WSBASE+'/ws/dxcluster?user_session_id='+encodeURIComponent(UUID));
    ws.onopen=function(){
      ws.send(JSON.stringify({type:isCW?'subscribe_cw_spots':'subscribe_digital_spots'}));
    };
    ws.onmessage=function(e){
      if(typeof e.data!=='string')return;
      try{
        var m=JSON.parse(e.data);
        if((m.type==='digital_spot'&&!isCW)||(m.type==='cw_spot'&&isCW))ingest(m.data||{});
      }catch(x){
        // One bad spot is dropped, never silently: counted, and logged at most every 10 s.
        window.__badSpots=(window.__badSpots||0)+1;
        var nw=Date.now();if(!window.__badSpotLog||nw-window.__badSpotLog>10000){window.__badSpotLog=nw;
          console.error('[fault] map dxcluster: dropped bad spot ('+window.__badSpots+' total)',x);}
      }
    };
    ws.onclose=function(){setTimeout(connect,3000);};
  }
  // Local/Kiwi (on-device decoder): the sidecar sends spots to only one
  // /ws/dxcluster client, so a second socket here would steal the decoder
  // panel's stream. Instead RN feeds us the spots it already has (each carries a
  // grid) via injected __digiPush — no extra connection, no conflict.
  if(LOCAL){
    window.__digiPush=function(json){try{var a=JSON.parse(json);for(var i=0;i<a.length;i++)ingest(a[i]);}catch(e){}};
    if(window.__pendingSpots){window.__digiPush(window.__pendingSpots);window.__pendingSpots=null;}
  }else{
    connect();
  }
}
${CARDS ? `
/* ★★★ beta97 THE CARDS' BRIDGE (every map off the track host): MAP CONTROLS' AUTO / FIT / ⌖, the KEY, zoom, the scale, the
 *  credits' place, a map tap — through each kind's __mapAuto / __pageFocus / __digiKey */
(function(){
  var sig='',popOpen=false;
  function tell(force){try{var a=window.__mapAuto,st=a?a.state():{on:false,paused:false};var c=map.getCenter(),z=map.getZoom(),gl=!!window.__GL;
    var o={t:'cardsState',auto:st.on?(st.paused?'paused':'on'):'off',aircraft:false,autoOk:!!a,mpp:Math.round(40075016.686*Math.cos((c.lat||0)*Math.PI/180)/((gl?512:256)*Math.pow(2,z))*100)/100,card:popOpen};
    var s2=JSON.stringify(o);if(!force&&s2===sig)return;sig=s2;rnPost(o);}catch(e){}}
  window.__cardsCtl=function(k){try{var a=window.__mapAuto;
    if(k==='auto'&&a)a.toggle();else if(k==='fit'&&a)a.fit();
    else if(k==='centre'&&(RX_LAT||RX_LON))map.setView([RX_LAT,RX_LON],Math.max(map.getZoom(),5));}catch(e){}tell(true);};
  window.__cardsZoom=function(d){try{if(d>0)map.zoomIn();else map.zoomOut();}catch(e){}};
  /* ★★★ beta97 the KEY: the MAP card's fold — read from the digital map's legend (its counts, refreshed) or #legbody */
  function legRootsO(){var d=document.getElementById('dleg');if(window.__digiKey&&d){window.__digiKey(false);return [d.querySelector('.dc')];}return [legBody];}
  window.__cardsKey=function(on){legOn=!!on;if(legT){clearInterval(legT);legT=null;}
    if(legOn){legTell(legRootsO(),rnPost,true);legT=setInterval(function(){legTell(legRootsO(),rnPost,false);},2000);}};
  window.__cardsBr=function(px){document.documentElement.style.setProperty('--cardsBrB',(Math.max(0,Number(px)||0))+'px');};
  setInterval(function(){if(document.visibilityState!=='hidden')tell(false);},1000);
  try{map.on('moveend',function(){tell(false);});map.on('click',function(){rnPost({t:'mapTap'});});}catch(e){}
  /* ★★★ 12-15 a popup (a spot's, a station's, an aircraft's) is this page's item card: it opens inside the room React Native
   *  gives the cards (the map pans it clear of the chips and the LIST — Leaflet's autoPan padding), React Native hears it
   *  open / shut (the LIST folds under it where there is no room beside it), and the folded LIST's chip shuts it */
  try{map.on('popupopen',function(){popOpen=true;tell(true);});map.on('popupclose',function(){popOpen=false;tell(true);});}catch(e){}
  window.__cardsArea=function(t,r,b,l){try{var P=L.Popup.prototype.options;P.autoPan=true;
    P.autoPanPaddingTopLeft=L.point(Math.max(0,Number(l)||0),Math.max(0,Number(t)||0));
    P.autoPanPaddingBottomRight=L.point(Math.max(0,Number(r)||0),Math.max(0,Number(b)||0));}catch(e){}};
  window.__cardShut=function(){try{map.closePopup();}catch(e){}};
})();` : ''}
</script>
</body></html>`;
}

// ── Component ─────────────────────────────────────────────────────────────────

/** ★★ 12-14 the amateur LAYERS chip's mark per layer (MapChrome draws ModeIcons; the web draws dots in the layer colour). */
const AM_CHIP_GLYPH: Record<string, ModeIconName> = { spots: 'spots', aprs: 'aprs', mesh: 'meshHex', beacons: 'beacon', overlay: 'map' };
/** ★ The ADS-B map's in-map toggles, per device (not per server: they are how this person likes the map). */
const ADSB_PREFS_KEY = 'lsv_adsb_map_prefs';
/** ★ V12 NDB: the beacon map's toggles (RINGS · UNHEARD · FIT), per device — the web's vibesdr.ndbMapPrefs. */
const NDB_PREFS_KEY = 'lsv_ndb_map_prefs';

/** SpotRow → the digital_spot `data` shape the WebView's norm() expects. */
function spotToData(s: SpotRow) {
  return {
    grid: s.grid, mode: s.mode, band: s.band, callsign: s.call,
    snr: s.snr, frequency: s.freqHz, distance_km: s.distKm, timestamp: s.time, ...(s.first ? { first: s.first } : {}),
    country: s.country, ...(s.radios?.length ? { radios: s.radios } : {}),
  };
}

/** ★★★ beta96 the Servers chip's props a map is handed — the waterfall chip's own (SDRScreen serversChipProps); the map places it. */
export type MapServersChip = Omit<React.ComponentProps<typeof ServersChip>,
  'top' | 'left' | 'compact' | 'edgeInset' | 'navId' | 'openToken' | 'closeToken' | 'onExpandedChange' | 'anchorRef' | 'onChipWidth'>;

/* ★★★ 12-14 THE NATIVE AIR & SEA MAP (src/components/nativemap) — this SESSION's state, kept across openings: a native
 *  map that failed to start (the WebView map is used until the app restarts) and the device tier, stepped down once if the
 *  first seconds' frames said it struggled (src/mapkit/mapTier.ts). */
let nativeFailedWhy = '';
let sessionTier: MapTier | null = null;
function nativeTierNow(): MapTier {
  if (!sessionTier) sessionTier = mapTier(tierSignalsOf(readNativeDeviceClass(), Platform.OS)).tier;
  return sessionTier;
}

export default function MapOverlay(
  { visible, kind, baseUrl, radioUrl, sessionUuid, onClose, local, wsBaseOverride, rxLat, rxLon, onPickCity, spots,
    disconnected, onBackToList, onRetry, adsbAircraft, adsbList, adsbStarted, adsbCapture, adsbFeedWarn, adsbGain, ndb, trk, safeInsets: safeInsetsProp, spotModes, overlay, only,
    shared, tune, dialLock, servers, leaveServer = false, cards, detailServer,
    storeWindows, onDigiWindow, aprsPoints, aprsFocus, amateur, amScope, amHttp, digiOverlay, digiRadios, digiWindow, digiTotals, spotsNoLoc }:
    MapOverlayProps & { spots?: SpotRow[]; spotModes?: string[]; spotsNoLoc?: SpotRow[] },
) {
  const webRef = useRef<WebView>(null);
  const winDim = useWindowDimensions();
  /* ★★★ 12-14 THE MAP MEASURES ITS OWN SAFE AREA (Stuart, iPhone on its side: the controls sat ~60 pt down from the top yet
   *  against the left edge under the Dynamic Island — the UPRIGHT insets, while the phone was sideways). The map is a Modal
   *  over the radio screen, and a screen hidden under a Modal is not told when the safe area changes on a rotation — so the
   *  parent's measured insets went stale. A SafeAreaProvider of the map's own, over its whole window, measures them here
   *  (InsetsProbe); the parent's until it has answered. */
  const [ownInsets, setOwnInsets] = useState<{ top: number; bottom: number; left: number; right: number } | null>(null);
  const safeInsets = ownInsets ?? safeInsetsProp;
  /* ★★ 12-14 THE MAP's OWN SIZE, measured (Stuart's Mac: the RATE pill sat mid-screen after the window grew — the iPad app on
   *  a Mac does not always hear a window resize through useWindowDimensions, while the map itself filled the new space).
   *  The window's size only until the first layout. */
  const [rootSize, setRootSize] = useState<{ w: number; h: number } | null>(null);
  const onRootLayout = useCallback((e: LayoutChangeEvent) => {
    const { width, height } = e.nativeEvent.layout;
    if (width > 0 && height > 0) setRootSize((o) => (o && Math.abs(o.w - width) < 0.5 && Math.abs(o.h - height) < 0.5 ? o : { w: width, h: height }));
  }, []);
  const winW = rootSize?.w ?? winDim.width, winH = rootSize?.h ?? winDim.height;
  /* ★★ b102 the page's safe area (its :root --rnT/R/B/L, read through --saT/R/B/L): Android's WebView leaves
   *  env(safe-area-inset-*) at 0 for the system bars, so the page is told the insets React Native measured. On every load
   *  (onLoadEnd) and whenever they change (rotation, split screen, a cutout moving sides) — never baked into the HTML, which
   *  would rebuild the map on every turn of the phone. */
  const siT = Math.round(safeInsets?.top ?? 0), siR = Math.round(safeInsets?.right ?? 0),
        siB = Math.round(safeInsets?.bottom ?? 0), siL = Math.round(safeInsets?.left ?? 0);
  const pushSafeInsets = () => webRef.current?.injectJavaScript(
    `(function(s){s.setProperty('--rnT','${siT}px');s.setProperty('--rnR','${siR}px');s.setProperty('--rnB','${siB}px');s.setProperty('--rnL','${siL}px');})(document.documentElement.style);true;`);
  useEffect(() => { if (visible) pushSafeInsets(); }, [visible, siT, siR, siB, siL]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ An OPAQUE full-screen modal over the receiver: the waterfall shader and the meters under it
   *  stop drawing while it is up (useScreenCovered) — otherwise the phone runs two GPU pictures, the
   *  map's and an invisible waterfall's. */
  useCoversScreen(visible && !!kind);
  /* ★★★ THE OS SAYS MEMORY IS TIGHT: THE MAP LETS GO FIRST. The renderer holds a RAM budget sized
   *  from the device (vibemap.js MEMORY BANDS) — preloaded layers, a data cache and canvas drawn
   *  past the screen edge so a drag never shows sea. On a memory warning it drops straight to the
   *  floor band: a narrower margin costs a moment of sea while dragging; being killed costs the
   *  whole map. Stuart: "use what we can without being intrusive". */
  useEffect(() => {
    const sub = AppState.addEventListener('memoryWarning', () => {
      webRef.current?.injectJavaScript('try{ if (window.VM && VM.shed) VM.shed(); }catch(e){} true;');
    });
    return () => sub.remove();
  }, []);
  const [ignored, setIgnored] = useState(false);

  // ★ Back (Backspace / Escape) closes the map. It is OUR page, so keys are not suppressed here — but nothing
  // was listening for a way out, and once inside a map a keyboard user was stuck.
  // ★★ AN OVERLAY (controller audit group B, 2026-10-20): it was not in the receiver screen's yield list, so the arrows
  //    and Enter pressed the receiver's controls BEHIND the map. Now the screen yields while it is up, and Back closes
  //    it only when it is on top — the city picker opened from it takes Back first (it used to close the MAP and leave
  //    the picker up).
  // ★★★ beta96 Back is onBackPress (below — mapExit.mapBackAction): the same for Android's Back, a pad's and a keyboard's.
  const backRef = useRef<() => void>(onClose);
  useOverlay(visible, { name: 'map', onBack: () => backRef.current() });
  useEffect(() => { if (!disconnected) setIgnored(false); }, [disconnected]);
  const injected = useRef<Set<string>>(new Set());
  /* ★★ THE GPU MAP'S FILES FIRST: copied into <documents>/mapgl/ once (mapglPack.ts). Until that
   *  answers, no page is built; if it FAILS, the page is built for Leaflet — a map, never a hole. */
  const [glOk, setGlOk] = useState<boolean | null>(null);
  const [glBase, setGlBase] = useState('mapgl/');
  /** ★★★ b96-satgrace why the GPU basemap gave way to Leaflet (the page's glfail) — shown on the map; null = it did not. */
  const [glNote, setGlNote] = useState<string | null>(null);
  useEffect(() => {   // ★ said for long enough to read, then out of the way (the simpler map stays for this screen)
    if (!glNote) return;
    const t = setTimeout(() => setGlNote(null), 15000);
    return () => clearTimeout(t);
  }, [glNote]);
  /* ★★★ b102 (GitHub #77) WHERE THE HIGH DETAIL TILES COME FROM — this phone's copy, else the server's (mapglDetailSource.ts
   *  pickDetailSource). The server is asked only when the map OPENS and only when this phone has no current copy: one 127-byte
   *  read of the pack's header. The page waits for that answer (a few seconds at most) so it is built once, with the right source. */
  const srvDetailUrl = useMemo(() => serverDetailUrl(detailServer), [detailServer]);
  /* ★ the phone's copy is looked at once per opening (a file stat) — not on every render of a map that re-renders every few s */
  const phoneDetail = useMemo(() => ({ installed: detailInstalled(), current: detailInstalled() && !detailOutdated() }),
                              [visible]);   // eslint-disable-line react-hooks/exhaustive-deps
  const phoneDetailCurrent = phoneDetail.current;
  /** undefined = still asking; null = the server has none; n = its pack's size */
  const [srvDetailBytes, setSrvDetailBytes] = useState<number | null | undefined>(undefined);
  useEffect(() => {
    if (!visible || glOk !== true) return;
    if (!srvDetailUrl || phoneDetailCurrent) { setSrvDetailBytes(null); return; }
    let dead = false;
    probeServerDetail(srvDetailUrl).then((b) => { if (!dead) setSrvDetailBytes(b); });
    return () => { dead = true; };
  }, [visible, glOk, srvDetailUrl, phoneDetailCurrent]);
  useEffect(() => { if (!visible) { setSrvDetailBytes(undefined); dropServerDetailCache(); } }, [visible]);
  const detailSrc: DetailSource = glOk ? pickDetailSource(
    { phoneInstalled: phoneDetail.installed, phoneCurrent: phoneDetailCurrent, serverBytes: srvDetailBytes ?? null }, DETAIL_BYTES) : 'none';
  const detailSrcRef = useRef<DetailSource>('none');
  detailSrcRef.current = detailSrc;
  /** ★★ the hint, said ONCE per map opening when a streamed tile first arrives: the server's maps are in use, and the phone
   *  can keep its own (the High Detail Maps row at the foot of the server list — InstancePickerScreen). */
  const [srvDetailHint, setSrvDetailHint] = useState(false);
  const srvDetailHinted = useRef(false);
  useEffect(() => { if (!visible) { srvDetailHinted.current = false; setSrvDetailHint(false); } }, [visible]);
  useEffect(() => {
    if (!srvDetailHint) return;
    const t = setTimeout(() => setSrvDetailHint(false), 9000);
    return () => clearTimeout(t);
  }, [srvDetailHint]);
  useEffect(() => {
    if (!visible || glOk !== null) return;
    let dead = false;
    ensureMapglPack().then((b) => { if (!dead) { setGlBase(b); setGlOk(true); } })
      .catch((e) => { console.warn('GPU map files unavailable, using Leaflet:', e); if (!dead) setGlOk(false); });
    return () => { dead = true; };
  }, [visible, glOk]);
  // ★★ The user's colours go INTO the page (2026-10-12): text colour (neon reading under Nixie, lifted for contrast as
  //   every surface lifts it), controls colour for keys. A change rebuilds the page — which only happens after leaving
  //   this screen for the menus (Stuart: "to change the colour of the map means youd have to exit its screen anyway").
  const fp = useFaceplate();
  const textRgb = fp.settings.display === 'nixie' ? '255,154,85' : fp.text.rgb;
  const ink = useMemo(() => ({ x: controlsText(textRgb), k: fp.controls.rgb, kt: controlsText(fp.controls.rgb) }),
                      [textRgb, fp.controls.rgb]);
  /* ★★ THE ADS-B MAP'S TOGGLES ARE REMEMBERED PER DEVICE (auto-zoom, fit, rings — drawn by the shared layer, which
   *  hands every change back as an `adsbPrefs` message). Read once before the page is built and passed IN; a change
   *  is written to storage and kept in a ref, never put back into the page's source — that would rebuild the map
   *  under the user's finger for a toggle it has already applied. */
  const adsbPrefsRef = useRef<AdsbMapPrefs | null>(null);
  const [adsbPrefsReady, setAdsbPrefsReady] = useState(false);
  useEffect(() => {
    if (kind !== 'airsea' || adsbPrefsReady) return;
    let dead = false;
    AsyncStorage.getItem(ADSB_PREFS_KEY)
      .then((v) => { adsbPrefsRef.current = parseAdsbMapPrefs(v); })
      .catch(() => { adsbPrefsRef.current = parseAdsbMapPrefs(null); })
      .finally(() => { if (!dead) setAdsbPrefsReady(true); });
    return () => { dead = true; };
  }, [kind, adsbPrefsReady]);
  /* ★★ V12 NDB: its toggles (RINGS · UNHEARD · FIT) are remembered per device the same way — read once before the page
   *  is built and passed IN; a change goes to the layer by injection and to storage, never back into the page's source. */
  const [ndbPrefs, setNdbPrefs] = useState<NdbMapPrefs | null>(null);
  const ndbPrefsAtBuild = useRef<NdbMapPrefs | null>(null);
  useEffect(() => {
    if (kind !== 'airsea' || ndbPrefs) return;   // ★ beta96 NDB lives on the AIR & SEA map
    let dead = false;
    AsyncStorage.getItem(NDB_PREFS_KEY)
      .then((v) => { if (!dead) setNdbPrefs(parseNdbMapPrefs(v)); })
      .catch(() => { if (!dead) setNdbPrefs(parseNdbMapPrefs(null)); });
    return () => { dead = true; };
  }, [kind, ndbPrefs]);
  if (ndbPrefs && !ndbPrefsAtBuild.current) ndbPrefsAtBuild.current = ndbPrefs;
  const ndbPrefsReady = !!ndbPrefs;
  /* ★★★ 12-14 THE NATIVE AIR & SEA MAP — ★★★ 12-15 every TRACK kind (AIR & SEA, APRS, DSC, ISM and the legacy per-mode kinds;
   *  src/mapkit/trackKinds.ts): the NATIVE MAPS setting on (the default), not a TV, the native map in this binary, the device
   *  not a fallback tier, and it has not failed this session. Otherwise the WebView map, as before. It hears the SAME calls
   *  the page hears (pageCall) and answers with the same messages (onWebMessage), so MapChrome is the WebView map's. */
  const [nativeFail, setNativeFail] = useState(nativeFailedWhy);
  const [tierNow, setTierNow] = useState<MapTier>(() => nativeTierNow());
  const nativeKind = isTrackKind(kind);
  const nativeMod = nativeKind ? nativeTrackMap() : null;
  const useNative = nativeKind && fp.settings.nativeMaps !== 'off' && !nativeFail && !!nativeMod && tierNow !== 'fallback';
  /* ★★★ 12-15 THE SPOT MAPS (AMATEUR / DIGI, CW) AND THE HFDL MAP, NATIVE TOO (NativeSpotMap / NativeHfdlMap) — the same rule
   *  (the setting, not failed this session, not a fallback tier, the view in this binary), the same bridge (pageCall in,
   *  onWebMessage out), the same MAP CARDS. The WebView page is their fallback, as it is the track maps'. */
  const spotKindNow = kind === 'digi' || kind === 'cw';
  const spotMod = spotKindNow ? nativeSpotMap() : null;
  const hfdlMod = kind === 'hfdl' ? nativeHfdlMap() : null;
  const nativeAllowed = fp.settings.nativeMaps !== 'off' && !nativeFail && tierNow !== 'fallback';
  const useNativeSpot = spotKindNow && nativeAllowed && !!spotMod;
  const useNativeHfdl = kind === 'hfdl' && nativeAllowed && !!hfdlMod;
  const useNativeAny = useNative || useNativeSpot || useNativeHfdl;
  /** ★★ 12-15 the MAP CARDS with a native map: no page to wait for (it is not built) — only for what the page waited for
   *  (AIR & SEA's stored toggles) */
  const nativeChromeOk = useNativeAny && (kind !== 'airsea' || (adsbPrefsReady && ndbPrefsReady));
  /** the last card room and LIST footprint the chrome told the map — replayed when a native map comes up (onReady) */
  const lastCardsArea = useRef<[number, number, number, number] | null>(null);
  const lastAmListWH = useRef<[number, number, number] | null>(null);
  const nativeRef = useRef<NativeTrackHandle>(null);
  const [nativeCard, setNativeCard] = useState<NativeCard | null>(null);
  const [nativeBudget, setNativeBudget] = useState('');
  const [nativeAdsbPrefs, setNativeAdsbPrefs] = useState<AdsbMapPrefs | null>(null);
  useEffect(() => { if (adsbPrefsReady && !nativeAdsbPrefs) setNativeAdsbPrefs(adsbPrefsRef.current ?? parseAdsbMapPrefs(null)); }, [adsbPrefsReady]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★★ 12-15 the aviation map's (avdata) ADS-B toggles: the layer's defaults each opening, never stored (the page's own rule —
   *  only AIR & SEA remembers them); the other kinds draw no aircraft keys */
  const [kindAcPrefs, setKindAcPrefs] = useState<AdsbMapPrefs>(() => parseAdsbMapPrefs(null));
  useEffect(() => { if (!visible) setKindAcPrefs(parseAdsbMapPrefs(null)); }, [visible, kind]);
  const nativePrefsNow = kind === 'airsea' ? nativeAdsbPrefs : kindAcPrefs;
  useEffect(() => { if (!visible) { setNativeCard(null); setNativeBudget(''); } }, [visible]);
  /* ★★ 12-15 NO PAGE WHILE A NATIVE MAP DRAWS: the WebView page (a few hundred KB of HTML, the map pack unpacked, the file
   *  written) was still made on every opening a native map was showing — the chrome waited for it. Now it is made only for
   *  the WebView: a native map that fails (onFail → nativeFail) turns useNativeAny off and the page is built then, as before. */
  const html = useMemo(
    () => (kind && !useNativeAny && glOk !== null && (kind !== 'airsea' || (adsbPrefsReady && ndbPrefsReady))
      && (glOk === false || srvDetailBytes !== undefined) ? buildHtml(kind, baseUrl, sessionUuid,   // ★★★ b102 #77 the server asked first
      { local, wsBase: wsBaseOverride, rxLat, rxLon, gl: glOk, detail: glOk && detailSrc !== 'none', glBase,
        adsbPrefs: adsbPrefsRef.current ?? undefined, radioUrl, ndbPrefs: ndbPrefsAtBuild.current ?? undefined, spotModes, only, leave: leaveServer, storeWindows }, ink) : ''),
    // ★ adsbPrefsRef / ndbPrefsAtBuild are read at build time only (see above) — deliberately not dependencies.
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [kind, useNativeAny, baseUrl, radioUrl, sessionUuid, local, wsBaseOverride, rxLat, rxLon, glOk, glBase, ink, srvDetailBytes !== undefined, detailSrc, adsbPrefsReady, ndbPrefsReady, spotModes?.join(','), only, leaveServer, storeWindows],
  );
  /* ★★★ THE PAGE IS WRITTEN TO DISK BESIDE THE MAP PACK AND LOADED FROM THERE.
   *
   *  ★★★ WHY, AND IT IS THE WHOLE POINT OF THIS REWORK. The page used to be handed to the WebView
   *      as an HTML STRING with the INSTANCE as its baseUrl, so that /addon/hfdl/* was same-origin
   *      (most UberSDRs send no CORS headers). That left the map data with nowhere to come from
   *      but the React Native bridge — ~15 MB of static geometry, several megabytes per layer,
   *      fetched one round trip at a time. The animation juddered and the map sometimes drew
   *      blank. Stuart: "that is what I want — maps stored on device so animations are smooth.
   *      That animation when it works is awesome."
   *  ★★ SO THE TWO WERE SWAPPED. The page now lives on a LOCAL origin with the pack unpacked
   *     beside it, and reads layers straight off the filesystem. The only thing left on the bridge
   *     is the aircraft feed — a few KB every five seconds, which is what a bridge is good at (see
   *     hostFetch). RN's own fetch is not bound by browser CORS, so an instance that sends none
   *     still works: the very thing the instance origin was there to buy.
   *  ★ Rewritten on every open. It is a few hundred KB and it must track the code that generates
   *    it — a cached page from a previous build is the kind of ghost nobody thinks to look for. */
  /* ★★★ beta96 THE PAGE IS KEPT WITH THE KIND IT WAS BUILT FOR AND THE OPENING IT WAS BUILT IN (utils/mapPage.ts — Mac
   *  Ha, 11-26: "EXIT AIS · SHIPPING MAP" over the ADS-B aircraft list). The file is the same file for every map, so a
   *  bare uri could not tell a new page from the old one: a mode changed under the open map (the shared dial) never
   *  reloaded the WebView, and the next opening mounted the WebView on the file still holding the LAST mode's page.
   *  Now a page is shown only for its own kind in its own opening, and a new one comes with a new id — the WebView's
   *  key — so it is loaded fresh. A rewrite for the same kind in the same opening keeps its id (no reload, as before). */
  const [page, setPage] = useState<MapPage<MapKind> | null>(null);
  const openSeq = useRef(0);
  const wasVisible = useRef(false);
  if (visible && !wasVisible.current) openSeq.current++;   // ★ counted in render, so the opening's first frame is already new
  wasVisible.current = visible;
  const pageIds = useRef(0);
  const shownPage = mapPageShown(page, visible, kind, openSeq.current);
  const pageUri = shownPage?.uri ?? null;
  useEffect(() => { if (!visible) setPage(null); }, [visible]);   // ★ nothing of this opening survives it
  const [packError, setPackError] = useState<string | null>(null);
  useEffect(() => {
    if (!visible || !kind || !html) return;
    let dead = false;
    const open = openSeq.current;
    (async () => {
      try {
        await ensureMapPack();
        const uri = await writeMapPage(html);
        if (!dead) { setPage((p) => mapPageWritten(p, uri, kind, open, () => ++pageIds.current)); setPackError(null); }
      } catch (e) {
        /* ★ Say so rather than showing an empty map for ever. A failure here means no basemap at
         *  all, which is exactly the silent-blank case this rework exists to end. */
        if (!dead) setPackError(String((e as Error)?.message || e));
      }
    })();
    return () => { dead = true; };
  }, [visible, kind, html]);

  // Inject any spots not yet pushed (newest-first), so markers/stats don't double
  // count. Local mode only — UberSDR maps own their WS.
  const pushSpots = (rows?: SpotRow[]) => {
    if (!local || !rows || rows.length === 0) return;
    const fresh = rows.filter(s => {
      const k = `${s.time}-${s.call}-${s.freqHz}`;
      if (injected.current.has(k)) return false;
      injected.current.add(k); return true;
    });
    if (!fresh.length) return;
    const json = JSON.stringify(fresh.map(spotToData));
    webRef.current?.injectJavaScript(
      `(window.__digiPush?window.__digiPush(${JSON.stringify(json)}):(window.__pendingSpots=${JSON.stringify(json)}));true;`,
    );
  };
  // Live updates push only the new ones.
  useEffect(() => { if (visible) pushSpots(spots); }, [local, visible, spots]); // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ V12 beta90 APRS on the DIGI MODES MAP: the whole list each time (it replaces), double-encoded as the spots are. */
  const pushAprs = () => {
    if (kind !== 'digi' || !aprsPoints) return;
    const lit = JSON.stringify(JSON.stringify(aprsPoints)).replace(/\u2028/g, '\\u2028').replace(/\u2029/g, '\\u2029');
    const f = JSON.stringify(String(aprsFocus || '').slice(0, 40));
    webRef.current?.injectJavaScript(`(window.__aprsPush?window.__aprsPush(${lit},${f}):(window.__pendingAprs=[${lit},${f}]));true;`);
  };
  useEffect(() => { if (visible) pushAprs(); }, [visible, aprsPoints, aprsFocus]); // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★★ beta96 stage 7 MESH, BEACONS and the live layer, double-encoded as the APRS points are; parked until the page's handler exists */
  const pushAm = () => {
    if (kind !== 'digi' || !amateur) return;
    const lit = JSON.stringify(JSON.stringify(amateur)).replace(/\u2028/g, '\\u2028').replace(/\u2029/g, '\\u2029');
    webRef.current?.injectJavaScript(`(window.__amPush?window.__amPush(${lit}):(window.__pendingAm=${lit}));true;`);
  };
  useEffect(() => { if (visible) pushAm(); }, [visible, amateur]); // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ V12 beta92 the radio filter's choices (logRadio.ts): null → [] (the select hides). Double-encoded as the spots are. */
  const radiosKey = JSON.stringify(digiRadios ?? []);
  useEffect(() => {
    if (!visible || kind !== 'digi') return;
    const lit = JSON.stringify(radiosKey).replace(/\u2028/g, '\\u2028').replace(/\u2029/g, '\\u2029');
    webRef.current?.injectJavaScript(`(window.__radiosPush?window.__radiosPush(${lit}):(window.__pendingRadios=${lit}));true;`);
  }, [visible, kind, radiosKey]); // eslint-disable-line react-hooks/exhaustive-deps
  const pushOverlay = () => {
    if (kind !== 'digi') return;
    const lit = JSON.stringify(JSON.stringify(digiOverlay ?? null)).replace(/\u2028/g, '\\u2028').replace(/\u2029/g, '\\u2029');
    webRef.current?.injectJavaScript(`(window.__digiOverlay?window.__digiOverlay(${lit}):(window.__pendingOverlay=${lit}));true;`);
  };
  useEffect(() => { if (visible) pushOverlay(); }, [visible, digiOverlay]); // eslint-disable-line react-hooks/exhaustive-deps
  const totalsKey = JSON.stringify(digiTotals ?? null);
  const pushTotals = () => {
    if (kind !== 'digi') return;
    webRef.current?.injectJavaScript(`window.__digiTotals&&window.__digiTotals(${JSON.stringify(totalsKey)});true;`);
  };
  useEffect(() => { if (visible) pushTotals(); }, [visible, totalsKey]); // eslint-disable-line react-hooks/exhaustive-deps
  const [digiWinShown, setDigiWinShown] = useState(digiWindow || '24h');
  useEffect(() => { if (digiWindow) setDigiWinShown(digiWindow); }, [digiWindow]);
  const pushWin = (w: string) => {
    if (kind !== 'digi' || !storeWindows) return;
    webRef.current?.injectJavaScript(`window.__digiWin&&window.__digiWin(${JSON.stringify(w)});true;`);
  };
  useEffect(() => { if (visible) pushWin(digiWinShown); }, [visible, digiWinShown, storeWindows]); // eslint-disable-line react-hooks/exhaustive-deps

  /* ★★★ beta96 stage 6: ADS-B mode's map is the AIR & SEA map. Its aircraft are that map's `_adsb` items (SDRScreen
   *  airSeaTrk → pushTrk, the same double-encoded literal); only its warnings and its list's body are ADS-B's own here. */
  const adsbLive = kind === 'airsea' && !!adsbList;
  /* ★★ V12 NDB: the layer's feed (ndbMapFeed — the web's renderMap) each report, double-encoded as ADS-B's is; the
   *  selected beacon (a marker tapped, or a row) is kept here so the list and the card follow. */
  const [ndbSel, setNdbSel] = useState(0);
  const ndbFeedLit = useMemo(() => {
    if (kind !== 'airsea' || !ndb?.report || useNative) return null;   // ★★★ 12-14 the native map takes the feed as a prop
    const f = ndbMapFeed(ndb.report, ndb.found);
    const shown = trk?.ndbShown !== false;   // ★ beta96 the NDB chip
    return JSON.stringify(JSON.stringify({ identified: ndb.report.identified, beacons: shown ? f.beacons : [], unheard: shown ? f.unheard : [] }))
      .replace(new RegExp(String.fromCharCode(0x2028), 'g'), '\\u2028')
      .replace(new RegExp(String.fromCharCode(0x2029), 'g'), '\\u2029');
  }, [kind, ndb?.report, ndb?.found, trk?.ndbShown, useNative]);   // eslint-disable-line react-hooks/exhaustive-deps
  const nativeNdb = useMemo(() => {
    if (!useNative || !ndb?.report) return null;
    const f = ndbMapFeed(ndb.report, ndb.found), shown = trk?.ndbShown !== false;
    return { beacons: shown ? f.beacons : [], unheard: shown ? f.unheard : [], showUnheard: ndbPrefs?.unheard !== false };
  }, [useNative, ndb?.report, ndb?.found, trk?.ndbShown, ndbPrefs?.unheard]);   // eslint-disable-line react-hooks/exhaustive-deps
  const pushNdb = () => {
    if (kind !== 'airsea' || !ndbFeedLit) return;
    webRef.current?.injectJavaScript(`(window.__ndbPush?window.__ndbPush(${ndbFeedLit}):(window.__pendingNdb=${ndbFeedLit}));true;`);
  };
  useEffect(() => { if (visible) pushNdb(); }, [visible, ndbFeedLit]);   // eslint-disable-line react-hooks/exhaustive-deps
  // ★ beta96 NDB ended while the map stays (opened from a menu, or the mode carried on): its layer leaves the map
  const ndbLive = kind === 'airsea' && !!ndb;
  useEffect(() => { if (!ndbLive) { setNdbSel(0); webRef.current?.injectJavaScript('window.__pendingNdb=null;window.__ndbOff&&window.__ndbOff();true;'); } }, [ndbLive]);
  const ndbJs = (fn: string, arg: unknown) => pageCall(fn, arg);
  const ndbChoose = (id: number, fromList: boolean) => {
    setNdbSel(id);
    if (!fromList) return;
    if (id) ndbJs('__ndbFocus', String(id)); else ndbJs('__ndbSelect', '');
  };
  const ndbSetPrefs = (p: Partial<NdbMapPrefs>) => {
    const next = { ...(ndbPrefs ?? parseNdbMapPrefs(null)), ...p };
    setNdbPrefs(next);
    AsyncStorage.setItem(NDB_PREFS_KEY, JSON.stringify(next)).catch(() => {});
    ndbJs('__ndbPrefs', p);
  };
  /* ★ V12 AIS / APRS: the items each report (they REPLACE — the server's list is the truth), double-encoded as ADS-B's are
   *  (a ship's name can never become source). Parked in __pendingTrk until the page's handler exists. */
  const isTrkKind = kind === 'ais' || kind === 'aprs' || kind === 'dsc' || kind === 'ism' || kind === 'navtex' || kind === 'sondes' || kind === 'avdata' || kind === 'vormap' || kind === 'airsea';
  /* ★★★ beta96 THE DIAL LOCK ON THE MAP (Stuart 11-26): EXIT (the page's key, Android back, a pad's Back) leaves a whole-radio
   *  mode, which retunes the shared radio — refused with the reason while the server says this listener may not move it. */
  const exitLocked = !!dialLock?.why && dialLock.exitMoves;
  const closeGuarded = () => { if (exitLocked && dialLock) { dialLock.onDialLocked(dialLock.why); return; } onClose(); };
  /* ★★★ beta96 (Stuart 11-27, Almere) THE SERVERS CHIP ON THE MAP, and BACK (Android's hardware Back, a pad's, a keyboard's):
   *  the menu open → Back closes it; a map-locked radio → Back LEAVES THE SERVER; a locked EXIT (ask before tuning, an owner's
   *  scan) → Back OFFERS to leave the server — it used to do nothing at all, and the map's Modal covers the waterfall's chip,
   *  so a touch user was stuck until a force quit; otherwise the map's own EXIT, as before. */
  //    ★★★ beta97 merge (b97-integrate): the map's way off is the cards' SERVERS card (LEAVE SERVER always works) — the beta96
  //    ServersChip is not drawn over the cards, so no chip menu is ever open here; the Back rule itself is unchanged.
  const chipOpen = false;
  const leave = () => { servers?.onBack(); };
  const onBackPress = () => {
    switch (mapBackAction({ chipOpen, locked: leaveServer, exitLocked, canLeave: !!servers })) {
      case 'collapse': return;
      case 'leave': leave(); return;
      case 'offer':
        appAlert(MAP_LEAVE_OFFER.title, MAP_LEAVE_OFFER.body(dialLock?.why ?? ''), [
          { text: MAP_LEAVE_OFFER.leave, onPress: leave },
          { text: MAP_LEAVE_OFFER.stay, style: 'cancel' },
        ]);
        return;
      default: closeGuarded();
    }
  };
  backRef.current = onBackPress;
  /* ★★★ beta97 THE MAP CARDS' STATE FROM THE PAGE: the camera keys (cardsState), a tap on the map (folds a card), the scale */
  const [cardsCtl, setCardsCtl] = useState<MapCtlState>({ auto: 'on', aircraft: false });
  const [cardsMpp, setCardsMpp] = useState(0);
  const [mapTapSeq, setMapTapSeq] = useState(0);
  /* ★★★ 12-15 an item's own card is open on the map (the native map's 'itemCard' message, the page's cardsState.card): MapChrome
   *  folds the LIST under it where there is no room beside the list (itemCardRoom), and brings it back when it shuts */
  const [itemCardOpen, setItemCardOpen] = useState(false);
  useEffect(() => { setItemCardOpen(false); }, [kind, visible]);
  const [legendItems, setLegendItems] = useState<LegendItem[]>([]);
  const [creditsOn, setCreditsOn] = useState(true);   // ★★★ beta97 the credits (the page shows them as the map opens)   // ★★★ beta97 the KEY fold (the page's legend, read)
  /** ★★★ beta97 the AMATEUR map's statistics, from the page (digiStats — the STATS card) */
  const [amStats, setAmStats] = useState<AmStatsIn | null>(null);
  useEffect(() => { if (!visible) setAmStats(null); }, [visible]);
  /** ★★★ beta97 the LIST of the maps off the track host (HFDL, spots, CW): the page's own rows (pageRowsTell) */
  const [pageRows, setPageRows] = useState<PageRow[]>([]);
  const [pageRowsN, setPageRowsN] = useState(0);   // ★★ beta98-2 how many the page's list rows were cut from (the list says N of M)
  useEffect(() => { if (!visible) setPageRows([]); }, [visible, kind]);
  const [spotSort, setSpotSort] = useState<'latest' | 'nearest'>('latest');
  const [spotFilter, setSpotFilter] = useState<AmFilterValue>({ mode: 'ALL', band: 'ALL', radio: '' });
  const [spotAge, setSpotAge] = useState('');
  const [spotKeyOn, setSpotKeyOn] = useState(false);
  useEffect(() => { if (!visible) { setSpotFilter({ mode: 'ALL', band: 'ALL', radio: '' }); setSpotAge(''); setSpotKeyOn(false); } }, [visible, kind]);
  useEffect(() => { if (!visible) { setCardsCtl({ auto: 'on', aircraft: false }); setCardsMpp(0); } }, [visible]);
  const trkRef = useRef(trk); trkRef.current = trk;
  /* ★★ V12 2026-11-01 THE NAVTEX CARDS' TEXT AND TRANSLATE: the page asks for a card's gallery file (only one of the
   *  items' own, by its safe name), React Native fetches it (the read auth) and sends it back as TEXT; then the gallery's
   *  own TRANSLATE plan (services/galleryTranslatePlan — GalleryOverlay's) decides whether the key is drawn, and runs it. */
  const cardTr = useRef(new Map<string, { text: string; plan: GalleryTrPlan | null; done: string | null; showing: boolean; busy: boolean; note: string }>());
  const pageCall = (fn: string, ...args: unknown[]) => {
    if (fn === '__cardsArea') lastCardsArea.current = [Number(args[0]) || 0, Number(args[1]) || 0, Number(args[2]) || 0, Number(args[3]) || 0];
    if (fn === '__amListWH') lastAmListWH.current = [Number(args[0]) || 0, Number(args[1]) || 0, Number(args[2]) || 0];
    if (useNativeAny) { nativeRef.current?.call(fn, ...args); return; }   // ★★★ 12-14 the native map hears the same calls (12-15: every kind)
    const lit = args.map((a) => JSON.stringify(a ?? null).replace(new RegExp(String.fromCharCode(0x2028), 'g'), '\\u2028').replace(new RegExp(String.fromCharCode(0x2029), 'g'), '\\u2029')).join(',');
    webRef.current?.injectJavaScript(`window.${fn}&&window.${fn}(${lit});true;`);
  };
  const onTrkCard = (f: string, title: string) => {
    const t = trkRef.current;
    if (!t?.cardText || !/^[A-Za-z0-9._-]{1,80}$/.test(f) || !t.items.some((i) => i._f === f)) return;
    const have = cardTr.current.get(f);
    if (have) { pageCall('__trkCardText', f, have.showing && have.done != null ? have.done : have.text); if (have.plan) { pageCall('__trkCardTrOk', f, `Translate from ${langName(have.plan.source)}`); pageCall('__trkCardTr', f, null, have.showing ? galleryTranslateBanner(have.plan) : have.note, have.showing, false); } return; }
    void t.cardText(f).then(async (r) => {
      pageCall('__trkCardText', f, r.text);
      if (!r.ok) return;
      const st = { text: r.text, plan: null as GalleryTrPlan | null, done: null as string | null, showing: false, busy: false, note: '' };
      if (cardTr.current.size > 100) cardTr.current.clear();
      cardTr.current.set(f, st);
      st.plan = await planGalleryTranslate(r.text, 'navtex', title, t.translateTo ?? '').catch(() => null);
      if (st.plan) pageCall('__trkCardTrOk', f, `Translate from ${langName(st.plan.source)}`);
    }).catch(() => pageCall('__trkCardText', f, 'Could not reach the server.'));
  };
  const onTrkTr = async (f: string) => {
    const st = cardTr.current.get(f);
    if (!st?.plan || st.busy) return;
    if (st.done != null) {
      st.showing = !st.showing;
      pageCall('__trkCardTr', f, st.showing ? st.done : st.text, st.showing ? `${galleryTranslateBanner(st.plan)}${st.note ? ' · ' + st.note : ''}` : '', st.showing, false);
      return;
    }
    st.busy = true; pageCall('__trkCardTr', f, null, '', false, true);
    const r = await runGalleryTranslate(st.plan).catch(() => ({ ok: false, text: '', note: 'The translation did not work on this phone.' }));
    st.busy = false;
    if (!r.ok) { st.note = r.note; pageCall('__trkCardTr', f, null, r.note, false, false); return; }
    st.done = r.text; st.showing = true; st.note = r.note;
    pageCall('__trkCardTr', f, r.text, `${galleryTranslateBanner(st.plan)}${r.note ? ' · ' + r.note : ''}`, true, false);
  };
  useEffect(() => { if (!visible) cardTr.current.clear(); }, [visible]);
  // ★ the line over the map (the warnings index being built)
  useEffect(() => { if (visible && (kind === 'navtex' || kind === 'airsea')) pageCall('__trkNote', trk?.note ?? ''); }, [visible, kind, trk?.note]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { if (visible && kind === 'airsea' && trk?.camera) pageCall('__trkCamera', trk.camera); }, [visible, kind, trk?.camera, pageUri]);   // eslint-disable-line react-hooks/exhaustive-deps
  const pushTrk = (items?: TrackItem[]) => {
    if (!isTrkKind || !items || useNative) return;   // ★★★ 12-14 the native map takes the items as a prop — no JSON string
    // ★★★ beta97 FIT TO: each item says which layer it is (mapChrome fitGroupOf) — the page frames one layer
    if (kind === 'airsea') items = items.map((it) => { const g = fitGroupOf(it as never); return g && (it as { _fg?: string })._fg !== g ? { ...it, _fg: g } : it; });
    const lit = JSON.stringify(JSON.stringify(items))
      .replace(new RegExp(String.fromCharCode(0x2028), 'g'), '\\u2028')
      .replace(new RegExp(String.fromCharCode(0x2029), 'g'), '\\u2029');
    webRef.current?.injectJavaScript(`(window.__trkPush?window.__trkPush(${lit}):(window.__pendingTrk=${lit}));true;`);
  };
  useEffect(() => { if (visible) pushTrk(trk?.items); }, [kind, visible, trk?.items]); // eslint-disable-line react-hooks/exhaustive-deps
  // ★ V12 2026-11-16 the AVIATION MAP's AIRPORTS layer (the basemap profile), live
  useEffect(() => { if (visible && trk?.profile) pageCall('__trkProfile', trk.profile); }, [visible, kind, trk?.profile]); // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ 12-15 an item's FIT TO-tagged copy is made once per item (fgCopies): a new copy every report gave the map a new object
   *  for every unchanged sea area / station, and it redid their shapes for each aircraft batch */
  const fgCopies = useRef(new WeakMap<object, TrackItem>());
  const nativeItems = useMemo(() => (useNative && trk ? (kind !== 'airsea' ? trk.items : trk.items.map((it) => {
    const g = fitGroupOf(it as never);
    if (!g || (it as { _fg?: string })._fg === g) return it;
    const had = fgCopies.current.get(it);
    if (had && (had as { _fg?: string })._fg === g) return had;
    const c = { ...it, _fg: g }; fgCopies.current.set(it, c); return c;
  })) : []), [useNative, trk?.items]);   // eslint-disable-line react-hooks/exhaustive-deps
  const [trkSel, setTrkSel] = useState<string | null>(null);
  /** ★★ beta96 the mesh route shown on the 'ism' page (its key) — the list's ROUTE key lights with it */
  const [trkRouteKey, setTrkRouteKey] = useState<string | null>(null);
  useEffect(() => { if (!visible) setTrkRouteKey(null); }, [visible]);
  const trkFocus = (key: string) => {
    setTrkSel(key);
    pageCall('__trkFocus', String(key));
  };
  const trkListW = useRef(0), trkListH = useRef(0);
  const trkFootprint = (w: number, h: number) => {
    trkListW.current = w; trkListH.current = h;
    pageCall('__trkListW', Math.round(w) || 0, Math.round(h) || 0);
  };
  // ★ the APRS box's row: found once the page has its items (onLoadEnd), and again if it changes while open
  useEffect(() => { if (visible && isTrkKind && trk?.focus) trkFocus(trk.focus); }, [visible, kind, trk?.focus]); // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { if (!visible) setTrkSel(null); }, [visible, kind]);

  /* ★★★ beta96 maps2 / beta97 THE AMATEUR MAP's LIST, IN TABS — SPOTS · APRS · MESH · BEACONS: the MAP CARDS' LIST drawer
   *  (MapChrome). The rows are amateurMap.ts amListRows — the web's rows, through the HEARD IN window (TIME in MAP CONTROLS): a
   *  spot says who heard it, a row centres its station (__amFocus). The tab: the viewer's pick, else the live layer's, else the
   *  one opened on (amTabNow). */
  const amOn = kind === 'digi' && !!amateur && !!storeWindows;
  /* ★★ 12-14 the popups' MESSAGES link shows only while the station card can open (amOn) — see popup() */
  //   ★★ 12-14 (649) AND on every page load (onLoadEnd): the page loads AFTER visible flips, starting a fresh <body>, so
  //   the first toggle landed on nothing and the link never showed.
  const amOnRef = useRef(amOn); amOnRef.current = amOn;
  const pushAmCardOk = () => webRef.current?.injectJavaScript(`try{document.body.classList.toggle('amCardOk',${amOnRef.current ? 'true' : 'false'});}catch(e){} true;`);
  useEffect(() => {
    if (visible) pushAmCardOk();
  }, [visible, amOn]); // eslint-disable-line react-hooks/exhaustive-deps
  const [amPick, setAmPick] = useState<AmLayer | 'messages' | ''>('');
  const [amSel, setAmSel] = useState<string | null>(null);
  const [amRouteKey, setAmRouteKey] = useState<string | null>(null);   // ★★ beta96 the AMATEUR page's mesh route shown
  const [amTick, setAmTick] = useState(0);
  useEffect(() => { if (!visible || !amOn) return; const t = setInterval(() => setAmTick((n) => n + 1), 30_000); return () => clearInterval(t); }, [visible, amOn]);   // ★ the ages move on
  useEffect(() => { if (!visible) { setAmPick(''); setAmSel(null); setAmRouteKey(null); } }, [visible]);
  /* ★★★ beta96 THE AMATEUR MAP's SCOPE (mapScope.ts — the web window's): OTHER RADIOS ON THIS SERVER (a stored station / a
   *  remembered mesh node another radio heard is hidden; this radio's live decodes are its own) and THIS SESSION (first heard
   *  since the map opened; a new live layer is a re-entry). The page draws through the same rule (__amScope); the list,
   *  its tabs and the SHOW counts follow from amData. Every entry is OBSERVED on each pass, so the session picked later knows
   *  what came before. */
  const amUp = visible && kind === 'digi';
  const [amSess, setAmSess] = useState(false);
  const [amT0, setAmT0] = useState(() => Math.floor(Date.now() / 1000));
  const amFirst = useRef(new FirstSeen());
  useEffect(() => { if (!amUp) { setAmSess(false); return; } setAmT0(Math.floor(Date.now() / 1000)); amFirst.current.clear(); }, [amUp, amateur?.live]);
  const amSc = useMemo<MapScope>(() => ({ mine: amScope?.mine ?? '', others: !amScope?.offered || amScope.others, t0: amSess ? amT0 : 0 }),
    [amScope?.mine, amScope?.offered, amScope?.others, amSess, amT0]);
  /* ★★ 12-14 RADIO (MAP CONTROLS) filters the stations themselves, as the web's mergeSpots does: the list, its counts, the
   *  BAND / MODE chips, STATS and the card all follow it (the page draws through it too: __digiSet) */
  const [amFilter, setAmFilter] = useState<AmFilterValue>({ mode: 'ALL', band: 'ALL', radio: '' });
  useEffect(() => { if (!visible) setAmFilter({ mode: 'ALL', band: 'ALL', radio: '' }); }, [visible]);
  const [amShow, setAmShow] = useState<Record<AmLayer, boolean>>({ spots: true, aprs: true, mesh: true, beacons: true });
  useEffect(() => { if (!visible) setAmShow({ spots: true, aprs: true, mesh: true, beacons: true }); }, [visible]);
  const amData = useMemo(() => {
    const nowS = Math.floor(Date.now() / 1000), fs = amFirst.current;
    const obs = <X,>(list: readonly X[], key: (x: X) => string, server: (x: X) => number | null) => list.map((x) => ({ x, f: fs.first(key(x), nowS, server(x)) }));
    const sp = obs(spots ?? [], (x) => `spot:${x.call}`, (x) => (x.first ? x.first / 1000 : null));
    const ap = obs((aprsPoints ?? []) as AmAprsIn[], (x) => `aprs:${x.key}`, () => null);
    const me = obs(amateur?.mesh ?? [], (x) => x.key, (x) => (x.fa != null ? nowS - x.fa : null));
    const bc = obs(amateur?.beacons ?? [], (x) => x.key, () => null);
    return {
      spots: scopeList(sp, amSc, (o) => o.x.radios, (o) => o.f).map((o) => o.x).filter((x) => amRadioOk(x.radios, amFilter.radio)),
      aprs: (amSc.t0 ? ap.filter((o) => scopeSessionOk(o.f, amSc)) : ap).map((o) => o.x),
      mesh: scopeList(me, amSc, (o) => o.x.radios, (o) => o.f).map((o) => o.x),
      beacons: (amSc.t0 ? bc.filter((o) => scopeSessionOk(o.f, amSc)) : bc).map((o) => o.x),
    };
  }, [spots, aprsPoints, amateur, amSc, amTick, amFilter.radio]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ 12-14 SOURCES off (only this radio's own): no RADIO chips — a pick would be a dead control — and the pick goes */
  const amRadiosOffered = amScope?.offered && !amScope.others ? null : (digiRadios ?? null);
  const amUnplacedN = amUnplaced(digiTotals ?? null, amFilter.radio);   // ★★ 12-14 heard without a locator, under the RADIO pick
  useEffect(() => {
    if (!amRadiosOffered && amFilter.radio) { setAmFilter((cur) => ({ ...cur, radio: '' })); pageCall('__digiSet', 'radio', ''); }
  }, [amRadiosOffered, amFilter.radio]);
  const amCounts = useMemo(() => (amateur ? amCountsOf(amData, amSc.t0 ? 'all' : digiWinShown, Date.now()) : null), [amateur, amData, amSc.t0, digiWinShown]);
  // ★ the page draws through the same scope and SHOW choice
  useEffect(() => {
    if (!visible || kind !== 'digi') return;
    const lit = JSON.stringify(JSON.stringify({ mine: amSc.mine, others: amSc.others, t0: amSc.t0, show: amShow }));
    webRef.current?.injectJavaScript(`(window.__amScope?window.__amScope(${lit}):(window.__pendingAmScope=${lit}));true;`);
  }, [visible, kind, amSc, amShow]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★★ b101 THE AMATEUR MAP AT THE WEB MAP's PARITY (web/client/src/digiMapPage.ts; docs/v12/APP-REST-PARITY.md):
   *   · BAND / MODE in MAP CONTROLS — a chip for each band and mode family the window holds, most heard first, with its
   *     count; each its own; ALL at the head turns them all on (or, all on, all off). Remembered on this device. The page
   *     draws through them (__digiOff), the list and the MESSAGES too.
   *   · MESSAGES — every FT8 / FT4 / WSPR / JS8 / … decode this server kept (24 h; digimsgs.json over this server's own HTTP),
   *     newest first, pages of 100, older pages from the server at the end; EXPAND / EXPLAIN (EXPLAIN = the decoder box's own
   *     setting); a station chosen → its own messages (the server's key=), "Messages with X · × ALL".
   *   · LIVE — the background CW / RTTY skimmers' signals now, unconfirmed ones too (skimlive.json, every 2 s while on).
   *   · A STATION's CARD — a SPOTS / MESSAGES / LIVE row opens it: its details and its messages (EXPAND / EXPLAIN).
   *  Never a cap: the list pages; the device's ceiling (avMsgCeiling — RAM-scaled) and "N of" say when it is full. */
  const amFams = useMemo(() => spotsListModes(spotModes && spotModes.length ? spotModes : Object.keys(DIGI_MODE_STYLE)), [spotModes]);
  const [amBandOff, setAmBandOff] = useState<Set<string>>(() => new Set());
  const [amModeOff, setAmModeOff] = useState<Set<string>>(() => new Set());
  useEffect(() => {
    AsyncStorage.getItem(AM_FILT_KEY).then((v) => {
      if (!v) return;
      const o = JSON.parse(v) || {};
      if (Array.isArray(o.bandOff)) setAmBandOff(new Set(o.bandOff.slice(0, 64).map(String)));
      if (Array.isArray(o.modeOff)) setAmModeOff(new Set(o.modeOff.slice(0, 64).map(String)));
    }).catch(() => {});
  }, []);
  const amFiltSet = (b: Set<string>, m: Set<string>) => {
    setAmBandOff(b); setAmModeOff(m);
    AsyncStorage.setItem(AM_FILT_KEY, JSON.stringify({ bandOff: [...b], modeOff: [...m] })).catch(() => {});
  };
  const pushOff = () => {
    if (kind !== 'digi' || !amOn) return;
    const lit = JSON.stringify(JSON.stringify({ band: [...amBandOff], mode: [...amModeOff] }));
    webRef.current?.injectJavaScript(`(window.__digiOff?window.__digiOff(${lit}):(window.__pendingDigiOff=${lit}));true;`);
  };
  useEffect(() => { if (visible) pushOff(); }, [visible, kind, amOn, amBandOff, amModeOff]);   // eslint-disable-line react-hooks/exhaustive-deps
  const amWinNow = amSc.t0 ? 'all' : digiWinShown;
  /** ★★★ 12-18 the window's no-locator stations under the RADIO pick (and THIS SESSION) — before BAND / MODE: the chips count
   *  them as the web's do (Mac Ha's "JTTY 1" was one), and the SPOTS list shows them (amNoLocShown) */
  const amNoLocAll = useMemo(() => (spotsNoLoc ?? []).filter((x) => amRadioOk(x.radios, amFilter.radio) && (!amSc.t0 || (x.first ?? x.time) >= amSc.t0 * 1000)),
    [spotsNoLoc, amFilter.radio, amSc.t0]);
  const amFacetsNow = useMemo(() => amFacets(amSpotsIn(amNoLocAll.length ? amData.spots.concat(amNoLocAll) : amData.spots, amWinNow, Date.now()), amFams), [amData.spots, amNoLocAll, amWinNow, amFams, amTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const amSpotsShown = useMemo(() => (amBandOff.size || amModeOff.size ? amData.spots.filter((x) => facetOk(x, amBandOff, amModeOff, amFams)) : amData.spots),
    [amData.spots, amBandOff, amModeOff, amFams]);
  /** ★★★ 12-18 HEARD WITHOUT A LOCATOR, IN THE SPOTS LIST (Stuart, after Mac Ha's lost first JTTY — counted by the MODE chip,
   *  on no map and in no list): the window's no-locator stations (the RADIO pick, BAND / MODE honoured) — rows, never drawn.
   *  A row opens the station's card and its messages (amOpenStation); there is nowhere on the map to fly to. */
  const amNoLocShown = useMemo(() => (amBandOff.size || amModeOff.size ? amNoLocAll.filter((x) => facetOk(x, amBandOff, amModeOff, amFams)) : amNoLocAll),
    [amNoLocAll, amBandOff, amModeOff, amFams]);

  // ── MESSAGES: one follower of this server's log (DigiLogFollower — the web window's; the 5 s floor, one call at a time) ──
  const amHttpRef = useRef(amHttp); amHttpRef.current = amHttp;
  const dmCeil = useMemo(() => avMsgCeiling(), []);
  const dmRef = useRef<DigiLogFollower | null>(null);
  const [dmV, setDmV] = useState(0);
  const [amMsgKey, setAmMsgKey] = useState('');
  const [dmExpand, setDmExpand] = useState(false);
  const [dmExplain, setDmExplain] = useState(false);
  useEffect(() => {
    AsyncStorage.multiGet([DM_EXPAND_KEY, DM_EXPLAIN_KEY, AM_LIVE_KEY]).then((kv) => {
      const ex = kv[1][1] === '1';
      setDmExplain(ex); setDmExpand(kv[0][1] === '1' || ex);   // ★ the box's rule: EXPLAIN reads the expanded rows
      setAmLive(kv[2][1] === '1');
    }).catch(() => {});
  }, []);
  const dmWindow = () => digiMsgWindowS(amSc.t0 ? 'all' : digiWinShown, Date.now() / 1000, amSc.t0 || null);
  const dmWindowRef = useRef(dmWindow); dmWindowRef.current = dmWindow;
  const dmWanted = visible && amOn && !!amHttp;
  useEffect(() => {
    if (!dmWanted) { dmRef.current?.stop(); dmRef.current = null; setAmMsgKey(''); setDmV((v) => v + 1); return; }
    const f = new DigiLogFollower({
      fetchJson: (q) => (amHttpRef.current ? amHttpRef.current(q) : Promise.resolve({ ok: false, status: 0, json: null })),
      ceiling: dmCeil, wanted: () => AppState.currentState === 'active', onChange: () => setDmV((v) => v + 1),
    });
    dmRef.current = f;
    f.setWindow(dmWindowRef.current()); void f.tick();
    const t = setInterval(() => { f.setWindow(dmWindowRef.current()); void f.tick(); }, 5000);   // ★ the follower floors it too
    return () => { clearInterval(t); f.stop(); };
  }, [dmWanted, dmCeil]);
  useEffect(() => { dmRef.current?.setWindow(dmWindow()); }, [digiWinShown, amSc.t0]);   // eslint-disable-line react-hooks/exhaustive-deps
  const amMsgPick = (call: string) => { const k = String(call || '').toUpperCase(); setAmMsgKey(k); dmRef.current?.setKey(k); };
  const dmView = useMemo(() => {
    const f = dmRef.current;
    if (!f || f.all.ok !== true) return null;
    const nowS = Date.now() / 1000, w = dmWindow();
    const st = f.shown(), useKey = st !== f.all;
    let list = avMsgInWindow(st.msgs, w, nowS);
    if (amMsgKey && !useKey) list = list.filter((m) => digiMsgHas(m, amMsgKey));
    const filt = amBandOff.size > 0 || amModeOff.size > 0;
    if (filt) list = list.filter((m) => facetOk({ band: m.band, mode: m.mode }, amBandOff, amModeOff, amFams));
    const words = avMsgLabel({ windowS: w, held: useKey ? list.length : f.all.msgs.length, total: st.total, capped: f.all.capped, log: true,
      session: !!amSc.t0, v2: f.all.v2, ceiling: dmCeil, coverS: f.all.spaceTrim && f.all.from ? nowS - f.all.from : null });
    const count = filt ? list.length : (f.all.v2 && (!amMsgKey || useKey) ? avLogCount(st, list.length) : list.length);
    return { list, words, count, st, filt };
  }, [dmV, amMsgKey, amBandOff, amModeOff, amFams, digiWinShown, amSc.t0, amTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const dmKey = (id: string) => {
    if (id === 'live') { amLiveFlip(); return; }
    if (id === 'expand') { const n = !dmExpand; setDmExpand(n); AsyncStorage.setItem(DM_EXPAND_KEY, n ? '1' : '0').catch(() => {}); return; }
    if (id === 'explain') {
      const n = !dmExplain; setDmExplain(n); if (n) setDmExpand(true);
      AsyncStorage.setItem(DM_EXPLAIN_KEY, n ? '1' : '0').catch(() => {});   // ★ one setting: the decoder box's EXPLAIN
    }
  };
  const dmExplainer = useMemo(() => (dmExplain ? { explainSpot, showRawUnder } : null), [dmExplain]);
  const amMe = rxLat || rxLon ? { lat: rxLat as number, lon: rxLon as number } : null;
  const dmRow = (m: DigiMsg) => digiMsgRowModel(m, { me: amMe, expand: dmExpand, explain: dmExplainer, countryOf: countryForCallsign });

  // ── LIVE: the skimmers' signals now (SkimLivePoller — the web window's; 2 s floor, only while on and the map is up) ──
  const [amLive, setAmLive] = useState(false);
  const amLiveRef = useRef(amLive); amLiveRef.current = amLive;
  const [skV, setSkV] = useState(0);
  const skRef = useRef<SkimLivePoller | null>(null);
  useEffect(() => {
    if (!dmWanted) { skRef.current?.stop(); skRef.current = null; setSkV((v) => v + 1); return; }
    const p = new SkimLivePoller({ url: SKIM_LIVE_PATH,
      fetchJson: (u) => (amHttpRef.current ? amHttpRef.current(u) : Promise.resolve({ ok: false, status: 0, json: null })),
      wanted: () => amLiveRef.current && AppState.currentState === 'active', onChange: () => setSkV((v) => v + 1) });
    skRef.current = p;
    p.tick(true);   // ★ one ask to learn whether this server has it (an older one: no LIVE key)
    return () => { p.stop(); };
  }, [dmWanted]);
  useEffect(() => { const p = skRef.current; if (!p) return; if (amLive && p.ok !== false) p.start(); else p.stop(); }, [amLive, skV]);
  const amLiveFlip = () => { const n = !amLive; setAmLive(n); AsyncStorage.setItem(AM_LIVE_KEY, n ? '1' : '0').catch(() => {}); };
  const skOk = skRef.current?.ok === true;

  // ── A STATION's CARD ──
  const [amCard, setAmCard] = useState('');
  useEffect(() => { if (!visible) setAmCard(''); }, [visible]);
  /** ★★ 12-14 the station once (amSpotsIn — the web's merge): its newest report, every report counted, the radios that heard it */
  const amStation = (call: string): AmStationIn | null => {
    const s = amSpotsIn((amData.spots as SpotRow[]).filter((x) => x.call === call), 'all', Date.now())[0];
    if (!s) return null;
    const ll = s.grid ? gridToLatLon(s.grid) : null;
    return { call, mode: s.mode, band: s.band, country: s.country, grid: s.grid, km: s.distKm ?? null, lat: ll?.lat ?? null, lon: ll?.lon ?? null,
      snr: s.snr ?? null, freqHz: s.freqHz || null, timeMs: s.time, src: s.src ?? null, bands: s.bands, modes: s.modes, count: s.count, radios: s.radios };
  };
  /** A station's card; the map centres on it (`focus`). ★★ 12-14 the MESSAGES follow it (key=) only when `msgs` — a SPOTS
   *  row, a STATS pick, the popup's MESSAGES › (the web's rowPick / msgOpen); a MESSAGES or LIVE row opens the card and leaves
   *  the list where it is (it used to jump to "Messages with X"). */
  const amOpenStation = (call: string, focus: boolean, msgs = false) => {
    if (!call) return;
    setAmCard(call);
    if (msgs && dmRef.current?.all.ok === true) amMsgPick(call);
    if (!focus) return;
    const s = (amData.spots as SpotRow[]).filter((x) => x.call === call).sort((a, b) => b.time - a.time)[0];
    if (s) amFocus(amSpotKey(s.call, s.band, s.mode));
  };
  const amCardEl = (() => {
    if (!amCard || !amOn) return null;
    const call = amCard, s = amStation(call), f = dmRef.current;
    const msgsOn = !!f && f.all.ok === true;
    let body = { total: 0, rows: [] as ReturnType<typeof dmRow>[], empty: '', more: '' };
    if (msgsOn) {
      const w = dmWindow(), nowS = Date.now() / 1000;
      const own = f!.one && f!.one.ok && f!.one.key === call ? { msgs: avMsgInWindow(f!.one.msgs, w, nowS), total: f!.one.total } : null;
      const v = amStationMsgs(call, { own, held: avMsgInWindow(f!.all.msgs, w, nowS), asked: !!f!.one });
      body = { total: v.total, rows: v.shown.map(dmRow), empty: v.empty, more: v.more };
    }
    const colour = s?.mode ? digiModeStyle(s.mode).colour : '#9fb0c2';
    return { key: call, title: call, colour, words: `${call} — station details and messages`, onClose: () => setAmCard(''),
      body: <AmStationBody lines={amStationLines(call, s, { me: amMe, nowMs: Date.now(), countryOf: countryForCallsign, radios: digiRadios ?? null })} msgsOn={msgsOn}
                           total={body.total} rows={body.rows} empty={body.empty} more={body.more} expand={dmExpand} explain={dmExplain}
                           onExpand={() => dmKey('expand')} onExplain={() => dmKey('explain')}
                           onMore={() => { amMsgPick(call); setAmPick('messages' as AmLayer); setAmLive(false); setAmCard(''); }}
                           onMsg={() => { if (s) amOpenStation(call, true); }} /> };
  })();
  const amList = useMemo(() => {
    if (!amOn || !amateur) return null;
    const now = Date.now(), win = amSc.t0 ? 'all' : digiWinShown;
    const d = { spots: amSpotsShown, aprs: amData.aprs, mesh: amData.mesh, beacons: amData.beacons };   // ★ digiAprsPoints' rows (DigiAprsPoint), through the scope; ★ b101 the spots through BAND / MODE
    const n = amCountsOf(d, win, now);
    const onMapSpots = n.spots;
    const noLocSt = amSpotsIn(amNoLocShown, win, now);   // ★ amListRows' own order (both walk amSpotsIn)
    const noLocRows = amListRows('spots', { spots: amNoLocShown }, win, now, (m) => digiModeStyle(m).colour)
      .map((r, i) => ({ ...r, key: `noloc:${r.name}`, noPos: true,
        second: [String(noLocSt[i]?.mode || '').toUpperCase(), noLocSt[i]?.band, noLocSt[i]?.country, 'no locator \u00b7 not on the map'].filter(Boolean).join(' \u00b7 ') }));
    n.spots += noLocRows.length;   // ★★★ 12-18 the SPOTS tab counts (and lists) them too
    const tabs: Array<AmLayer | 'messages'> = amTabs(n, amateur.live, amateur.opened ?? '');
    // ★★★ b101 MESSAGES beside the stations, wherever this server keeps the log (its first answer came back)
    if (dmView) tabs.splice(Math.max(0, tabs.indexOf('spots') + 1), 0, 'messages');
    const tab: AmLayer | 'messages' = amPick === 'messages' && dmView ? 'messages' : amTabNow(tabs.filter((t): t is AmLayer => t !== 'messages'), amPick === 'messages' ? '' : amPick, amateur.live, amateur.opened ?? '');
    const label = (t: AmLayer | 'messages') => (t === 'messages' ? `MESSAGES \u00b7 ${dmView!.words}` : `${amateur.live === t ? '\u25cf ' : ''}${AM_TAB_LABEL[t]}`);
    const cnt = (t: AmLayer | 'messages') => (t === 'messages' ? dmView!.count : n[t]);
    return { tabs: tabs.map((t) => ({ id: t, label: label(t), n: cnt(t) })), tab,
             rows: tab === 'messages' ? [] : tab === 'spots' ? amListRows(tab, d, win, now, (m) => digiModeStyle(m).colour).concat(noLocRows) : amListRows(tab, d, win, now, (m) => digiModeStyle(m).colour),
             empty: tab === 'messages' ? '' : amEmptyWords(tab),
             noun: tab === 'messages' ? 'messages' : AM_TAB_LABEL[tab].toLowerCase(),   // ★★★ 11-30 every row, a page of 100 drawn (MapChrome) — the bar says the total
             status: amListStatus((amShow.spots ? onMapSpots : 0) + (amShow.aprs ? n.aprs : 0) + (amShow.mesh ? n.mesh : 0) + (amShow.beacons ? n.beacons : 0), amShow.spots ? amUnplacedN : 0,
                     [amScope?.offered && !amScope.others ? 'Only this radio\u2019s own decodes' : '',
                      amSc.t0 ? `First heard since ${new Date(amSc.t0 * 1000).toISOString().slice(11, 16)} UTC (this session)` : `Heard in ${DIGI_WINDOWS.find((w) => w.id === win)?.words ?? 'this window'}${digiSinceWords(win, now)}`,
                      'background decoding and every listener', amBandOff.size || amModeOff.size ? 'BAND / MODE filtered' : '']) };
  }, [amOn, amateur, amData, amSpotsShown, amNoLocShown, amSc, amScope?.offered, amScope?.others, digiWinShown, amPick, amTick, dmView, amBandOff, amModeOff, amShow, amUnplacedN]);   // eslint-disable-line react-hooks/exhaustive-deps
  /** ★★ 12-14 the empty map's words (the web's render — amCards.ts amEmptyMapWords): the cards' notice while nothing shows */
  const amEmptyNote = (() => {
    if (!amList || !amCounts) return '';
    const sp = amCountsOf({ spots: amSpotsShown }, amSc.t0 ? 'all' : digiWinShown, Date.now()).spots;
    const shown = (amShow.spots ? sp : 0) + (amShow.aprs ? amCounts.aprs : 0) + (amShow.mesh ? amCounts.mesh : 0) + (amShow.beacons ? amCounts.beacons : 0);
    return amEmptyMapWords(shown, { windowWords: amSc.t0 ? 'this session' : DIGI_WINDOWS.find((w) => w.id === digiWinShown)?.words ?? '',
                                    srvOk: !!digiTotals?.srvOk, aprsOnly: amShow.aprs && !amShow.spots });
  })();
  /* ★★★ beta97 THE AMATEUR MAP ON THE CARDS: a server that keeps stations (the same flag the page is built with) */
  const amCards = kind === 'digi' && !!storeWindows;
  const [amKeyOn, setAmKeyOn] = useState(false);
  const [amSort, setAmSort] = useState<'latest' | 'nearest'>('latest');
  useEffect(() => { if (!visible) setAmKeyOn(false); }, [visible]);
  /** LAYERS (amCards.ts amLayerRows — the web's): a row while the layer holds something, is live or was opened on; the live one
   *  first; each its words; SPOTS counted as drawn (BAND / MODE / RADIO). The chip with 2+ rows, or one that is not SPOTS. */
  const amLayerSet = amateur && amCounts ? amLayerRows({ ...amCounts, spots: amCountsOf({ spots: amSpotsShown }, amSc.t0 ? 'all' : digiWinShown, Date.now()).spots },
                                                       { live: amateur.live, opened: amateur.opened ?? '', store: !!storeWindows }) : null;
  const amLayers: MapLayerRow[] = amLayerSet ? amLayerSet.rows : [];
  /** RATE (amCards.ts amRateRows — the web's): this radio's LIVE spots by mode over 5 minutes; the other radios / background
   *  decoding as their own rows. The store's rows are never counted as this radio's. */
  const amRate = useMemo(() => {
    if (!amCards) return [];
    return amRateRows((spots ?? []) as SpotRow[], { nowMs: Date.now(), mine: amScope?.mine ?? '', radios: digiRadios ?? null, famOf: (m) => digiModeFamily(m, amFams) });
  }, [amCards, spots, amTick, amScope?.mine, digiRadios, amFams]);   // eslint-disable-line react-hooks/exhaustive-deps
  /** ★★★ 12-14 STATS (amCards.ts amStatsOf / amStatsSectionsWeb — the web's card): over the stations as drawn (window, scope,
   *  BAND / MODE, RADIO; SPOTS on), with the TOTALS; APRS while its layer is on. A station's row opens its card. */
  const amStatsWeb = useMemo(() => {
    if (!amCards || !amateur) return [] as MapStatsSection[];
    const win = amSc.t0 ? 'all' : digiWinShown, now = Date.now();
    const items = amShow.spots ? amSpotsIn(amSpotsShown, win, now).map((x) => amStatItem(x, (m) => digiModeFamily(m, amFams), (g) => gridToLatLon(g))) : [];
    const aprs = amShow.aprs ? (amData.aprs as AmStatAprs[]).filter((a) => amKeep(a.age, win)) : [];
    return amStatsSectionsWeb(amStatsOf(items, amMe), items, { totals: digiTotals ?? null, unplaced: amUnplacedN, radioPick: amFilter.radio, aprs });
  }, [amCards, amateur, amSpotsShown, amData.aprs, amSc.t0, digiWinShown, amShow.spots, amShow.aprs, amFams, digiTotals, amUnplacedN, amFilter.radio, rxLat, rxLon, amTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const amStatsPick = (k: string) => {
    if (k.startsWith('spot:')) { amOpenStation(k.slice(5), true, true); return; }
    if (k) amFocus(k);
  };
  const amFocus = (key: string) => {
    setAmSel(key);
    pageCall('__amFocus', String(key).slice(0, 120));
  };
  useEffect(() => { if (visible && kind === 'digi' && !amOn) pageCall('__amListWH', 0, 0, 0); }, [visible, kind, amOn]);   // eslint-disable-line react-hooks/exhaustive-deps
  /** ★★★ b101 the LIST's body for the amateur map: the MESSAGES tab, LIVE, or the layer's rows (MapChrome ListIn) */
  const amListIn = (() => {
    if (!amList) return null;
    const keys: Array<{ id: string; label: string; on?: boolean; words: string }> = skOk ? [{ id: 'live', label: 'LIVE', on: amLive,
      words: amLive ? 'Back to the lists (confirmed spots)' : 'Every CW and RTTY signal the skimmers are decoding now, unconfirmed ones too' }] : [];
    const exKeys = [{ id: 'expand', label: dmExpand ? 'COLLAPSE' : 'EXPAND', on: dmExpand, words: dmExpand ? 'One line a message' : 'Show each message\u2019s locator, distance, bearing, exact time, SNR, DT and frequency' },
                    { id: 'explain', label: dmExplain ? 'RAW' : 'EXPLAIN', on: dmExplain, words: dmExplain ? 'Show the messages as sent' : 'Explain the messages in plain English (press again for the messages as sent)' }];
    if (amLive && skOk) {
      const rows = skRef.current?.rows ?? [], nowMs = Date.now();
      return { rows: [] as TrackRow[], extraRows: rows.map((r) => { const m = skimRowModel(r, { explain: dmExplain, plain: plainEnglish, now: nowMs });
                 return <SkimRowView key={m.key} r={m} onPress={() => { if (m.call) amOpenStation(m.call, true); }} />; }),
               extraCount: rows.length, total: rows.length, count: rows.length, noun: 'signals', ctx: 'live', empty: skimEmptyWords(skRef.current?.ok ?? null),
               status: skimStatusWords(rows), keys: [...keys, exKeys[1]], tabs: [], sort: null };
    }
    if (amList.tab === 'messages' && dmView) {
      const msgs = dmView.list;
      const endW = avLogEndWords({ drawn: msgs.length, held: msgs.length, st: dmView.st, ceiling: dmCeil, who: 'a station' });
      return { rows: [] as TrackRow[], extraRows: msgs.map((m) => { const r = dmRow(m); return <DigiMsgRowView key={r.key} r={r} onPress={() => amOpenStation(m.call, true)} />; }),
               extraCount: msgs.length, total: Math.max(dmView.count, msgs.length), count: dmView.count, noun: 'messages', ctx: `messages|${amMsgKey}`,
               more: endW, beyond: !!dmView.st.v2 && !!dmView.st.more && msgs.length < dmCeil, onBeyond: () => dmRef.current?.older(), fetching: 'Fetching older messages from the server\u2026',
               empty: amMsgKey ? `No messages with ${amMsgKey} in this window.` : 'No decodes in this window yet \u2014 every FT8, FT4, WSPR, JS8 \u2026 message this server decodes is kept here for 24 hours.',
               status: `${dmView.count.toLocaleString('en-GB')} message${dmView.count === 1 ? '' : 's'}${amMsgKey ? ` with ${amMsgKey}` : ''}${dmView.filt ? ' (BAND / MODE filtered)' : ''}`,
               filter: amMsgKey ? `Messages with ${amMsgKey}` : '', onFilterClear: () => amMsgPick(''), keys: [...keys, ...exKeys], sort: null };
    }
    return { rows: amSortRows(amList.rows as unknown as TrackRow[], amSort), empty: amList.empty, status: amList.status, noun: amList.noun,
             ctx: `${amList.tab}|${amSort}|${[...amBandOff].join(',')}|${[...amModeOff].join(',')}`, keys,
             sort: amSort as string | null, onSort: (x: string) => setAmSort(x === 'nearest' ? 'nearest' : 'latest') };
  })();   // ★ no list on the maps off the cards

  /* ★ THE PAGE's MESSAGES — the WebView's, and since 12-14 the native AIR & SEA map's (the same objects, JSON). */
  const onWebMessage = (e: { nativeEvent: { data: string } }) => {
            const d = e.nativeEvent.data;
            if (d === 'close') return closeGuarded();
            if (d === 'pickCity') return onPickCity?.();
            /* ★★ THE PAGE ASKING US FOR BASEMAP DATA. Anything that is not one of the two legacy
             *  bare-string messages is JSON; an unparseable message is ignored rather than thrown,
             *  because a map that stops talking is worse than a map missing one layer. */
            let m: { t?: string; id?: string; file?: string } | null = null;
            try { m = JSON.parse(d); }
            catch (err) { noteFault('map-webview', 'bad-json', err, `len=${String(d).length}`); return; }
            /* ★ The ADS-B layer's toggles changed — remember them for this device (see adsbPrefsRef). Re-parsed, so
             *  only three booleans ever reach storage whatever the page sent. */
            // ★ V12 NDB: a marker tapped (or the selection cleared) — the list's row and the card follow
            if (m && (m as any).t === 'ndbSel') {
              const k = Number((m as any).key);
              ndbChoose(Number.isFinite(k) && k > 0 ? Math.floor(k) : 0, false);
              return;
            }
            // ★ beta90 the DIGI MODES MAP's window changed (its age filter): React Native asks the station store for it
            if (m && (m as any).t === 'cardsState') {   // ★★★ beta97 the MAP card's keys, read back (checked, never trusted)
              const q = m as any;
              const auto = q.auto === 'paused' ? 'paused' : q.auto === 'off' ? 'off' : 'on';
              // ★★★ 12-21 the two AUTO keys' owner + what there is to follow (checked like the rest)
              const choice = q.choice === 'snap' || q.choice === 'fit' || q.choice === 'off' ? q.choice : undefined;
              const kinds = q.snapKinds && typeof q.snapKinds === 'object' ? { hfdl: q.snapKinds.hfdl === true, dsc: q.snapKinds.dsc === true } : undefined;
              setCardsCtl({ auto, ...(q.snap === 'on' || q.snap === 'off' ? { snap: q.snap, ...(choice ? { choice } : {}), ...(kinds ? { snapKinds: kinds } : {}) } : {}), aircraft: q.aircraft === true, rings: q.rings === true, range: q.range === true, rangeOffered: q.rangeOffered === true, labels: q.labels !== false,
                            rx: !!(rxLat || rxLon) });   // ★★ 12-14 RINGS greyed without the receiver's place
              const mpp = Number(q.mpp);
              if (Number.isFinite(mpp) && mpp > 0 && mpp < 1e6) setCardsMpp(mpp);
              if (typeof q.card === 'boolean') setItemCardOpen(q.card);   // ★★★ 12-15 the WebView page's item card / popup
              return;
            }
            if (m && (m as any).t === 'mapTap') { setMapTapSeq((n) => n + 1); return; }
            if (m && (m as any).t === 'itemCard') { setItemCardOpen((m as any).open === true); return; }   // ★★★ 12-15 the fold
            if (m && (m as any).t === 'credits') { setCreditsOn((m as any).on === true); return; }   // ★★★ beta97 the (i)
            if (m && (m as any).t === 'legend') { setLegendItems(legendClean((m as any).items)); return; }   // ★★★ beta97 the KEY fold's items
            if (m && (m as any).t === 'amStats') { setAmStats(amStatsClean(m)); return; }
            if (m && (m as any).t === 'amStation') {   // ★★ 12-14 a popup's MESSAGES › — the station's card (web parity)
              const c = String((m as any).call ?? '').toUpperCase();
              if (amOn && /^[A-Z0-9/]{2,16}$/.test(c)) amOpenStation(c, false, true);   // ★ its explicit ask: the card AND its messages
              return;
            }
            if (m && (m as any).t === 'cardsState' && (m as any).autoOk === false) { /* no camera key on this map */ }
            if (m && (m as any).t === 'pageRows') { const pr = pageRowsClean((m as any).rows); setPageRows(pr); setPageRowsN(Math.max(pr.length, Math.min(1e7, Number((m as any).n) || 0))); return; }   // ★★★ beta97 the LIST of the maps off the track host
            if (m && (m as any).t === 'digiWindow') {
              const w = String((m as any).w ?? '');
              if (/^(1h|24h|7d|30d|all)$/.test(w)) onDigiWindow?.(w);
              return;
            }
            /* ★ V12 AIS / APRS: the map's selection (the list's row follows), and a track asked for — answered with
             *  [lat, lon] numbers only, whatever the asker returns. The key is checked against the items we sent. */
            if (m && (m as any).t === 'amRoute') {   // ★★ beta96 the AMATEUR page drew / cleared a mesh route
              const k = (m as any).key;
              setAmRouteKey(typeof k === 'string' && k.length <= 60 ? k : null);
              return;
            }
            if (m && (m as any).t === 'trkRoute') {   // ★★ beta96 the page drew / cleared a mesh route
              const k = (m as any).key;
              setTrkRouteKey(typeof k === 'string' && k.length <= 40 ? k : null);
              return;
            }
            if (m && (m as any).t === 'trkSel') {
              const k = (m as any).key;
              setTrkSel(typeof k === 'string' && k.length <= 40 ? k : null);
              if (typeof k === 'string' && k.length <= 40) trk?.onPick?.(k);   // ★ beta96 an aircraft tapped → its MESSAGES
              return;
            }
            if (m && (m as any).t === 'trkView') {   // ★ beta95 the view moved: the sea areas in it (numbers only, checked)
              const b = (m as any).b;
              if (Array.isArray(b) && b.length === 4 && b.every((v: unknown) => typeof v === 'number' && Number.isFinite(v) && Math.abs(v) <= 1080)) trkRef.current?.onView?.(b as [number, number, number, number]);
              return;
            }
            if (m && (m as any).t === 'trkCard') { onTrkCard(String((m as any).f ?? '').slice(0, 80), String((m as any).title ?? '').slice(0, 80)); return; }
            if (m && (m as any).t === 'trkTr') { void onTrkTr(String((m as any).f ?? '').slice(0, 80)); return; }
            if (m && (m as any).t === 'trkTrail') {
              const k = String((m as any).key ?? '').slice(0, 40);
              const answer = (pts: [number, number][]) => {
                const clean = (Array.isArray(pts) ? pts : []).filter((q) => Array.isArray(q) && Number.isFinite(q[0]) && Number.isFinite(q[1]))
                  .slice(-400).map((q) => [Number(q[0]), Number(q[1])]);
                webRef.current?.injectJavaScript(`window.__trkTrail&&window.__trkTrail(${JSON.stringify(k)},${JSON.stringify(clean)});true;`);
              };
              const t = trkRef.current;
              if (!t || !t.items.some((i) => i.key === k)) { answer([]); return; }
              t.trail(k).then(answer, () => answer([]));
              return;
            }
            if (m && (m as any).t === 'adsbPrefs') {
              const pr = parseAdsbMapPrefs(JSON.stringify((m as any).prefs ?? null));
              if (kind !== 'airsea') { setKindAcPrefs(pr); return; }   // ★★★ 12-15 the aviation map's: this opening only (the page's rule)
              adsbPrefsRef.current = pr;
              setNativeAdsbPrefs(pr);
              AsyncStorage.setItem(ADSB_PREFS_KEY, JSON.stringify(pr)).catch(() => {});
              return;
            }
            /* ★★★ THE INSTANCE FETCH, DONE HERE INSTEAD OF IN THE PAGE. See hostFetch: RN is not
             *  bound by browser CORS, so this reaches an UberSDR that sends no CORS headers —
             *  which is what the instance-origin trick was for, and it frees the page to live on
             *  a local origin with the map pack on disk beside it.
             *  ★ A failure answers null rather than throwing: every caller in the page already
             *    treats that as "no data this tick", which is what a poll loop wants. */
            /* ★★ A BYTE RANGE OF THE HIGH-DETAIL PACK (mapglDetail.ts): the WebView cannot read part of a
             *  file, React Native can. A few KB per close-zoom tile; null = coarse map there. */
            if (m && (m as any).t === 'mgrange' && (m as any).id) {
              const id = String((m as any).id);
              const off = Number((m as any).off) || 0, len = Number((m as any).len) || 0;
              const deliver = (b64: string | null) => webRef.current?.injectJavaScript(
                `window.__mgDeliver&&window.__mgDeliver(${JSON.stringify(id)},${b64 ? JSON.stringify(b64) : 'null'});true;`);
              /* ★★★ b102 (GitHub #77) or THE SERVER's pack, by HTTP Range from React Native (mapglServerDetail.ts) — the page
               *  cannot tell the two apart. Only what the map asks for, when it asks. */
              if (detailSrcRef.current === 'server' && srvDetailUrl) {
                readServerDetailRange(srvDetailUrl, off, len).then((b64) => {
                  if (b64 && !srvDetailHinted.current) { srvDetailHinted.current = true; setSrvDetailHint(true); }
                  deliver(b64);
                });
                return;
              }
              deliver(readDetailRange(off, len));
              return;
            }
            /* ★★★ beta96 A BYTE RANGE OF A BUNDLED PACK (basic / relief / runways — mapglPack.ts readPackRange): read by
             *  range like the detail pack, never whole into the page. */
            /* ★★★ b96-satgrace THE GPU BASEMAP COULD NOT START (the basic pack unreadable after the page's retries —
             *  mapPackRead.ts): never ships over no land, silently. The page is rebuilt on the Leaflet map (glOk false, the
             *  same fallback as no WebGL 2 or no files) and the reason is shown on it (glNote). */
            if (m && (m as any).t === 'glfail') {
              const why = String((m as any).why || 'the map files could not be read');
              console.warn('GPU map failed, rebuilding on Leaflet:', why);
              setGlNote(`The detailed map could not load its land (${why}) — showing the simpler map instead.`);
              setGlOk(false);
              return;
            }
            if (m && (m as any).t === 'mgpack' && (m as any).id) {
              const id = String((m as any).id);
              const b64 = readPackRange(glBase, String((m as any).f || ''), Number((m as any).off) || 0, Number((m as any).len) || 0);
              webRef.current?.injectJavaScript(
                `window.__mgDeliver&&window.__mgDeliver(${JSON.stringify(id)},${b64 ? JSON.stringify(b64) : 'null'});true;`);
              return;
            }
            if (m && (m as any).t === 'hostfetch' && (m as any).id) {
              const id = String((m as any).id);
              const path = String((m as any).path || '');
              const deliver = (body: string) =>
                webRef.current?.injectJavaScript(
                  `window.__hfDeliver&&window.__hfDeliver(${JSON.stringify(id)},${body});true;`);
              /* ★★★ ONLY THE PATHS THE PAGE ACTUALLY ASKS FOR. This is React Native's fetch — no CORS, and on
               *  the instance's own origin — so an injected script must not be able to steer it anywhere else:
               *  '@' or '//' would change the HOST once appended to the base, '..' or '\\' would leave the path. */
              if (!isAllowedHostFetchPath(path)) { deliver('null'); return; }
              const url = baseUrl.replace(/\/+$/, '') + path;
              fetch(url, { signal: AbortSignal.timeout(10000) })
                .then(r => (r.ok ? r.text() : null))
                .then(t => {
                  /* ★ Parsed here so a malformed body becomes null rather than a syntax error
                   *  injected into the page — the RDS lesson: one bad payload must not take the
                   *  whole thing down. */
                  if (t === null) { deliver('null'); return; }
                  try { JSON.parse(t); } catch { deliver('null'); return; }
                  // ★ Valid JSON is not yet valid JS SOURCE: U+2028/2029 end a line there (see mapdata below).
                  deliver(t.replace(new RegExp(String.fromCharCode(0x2028), 'g'), '\\u2028')
                           .replace(new RegExp(String.fromCharCode(0x2029), 'g'), '\\u2029'));
                })
                .catch(() => deliver('null'));
              return;
            }
            if (!m || m.t !== 'mapdata' || !m.id) return;
            const get = m.file ? MAPDATA_FILES[m.file] : undefined;
            /* ★ A file we do not carry (a tier2 shard, a relief tile) is answered with null, i.e.
             *  a 404 — the renderer's own "pack not installed" path, which draws a coarser map.
             *  ✗ Never leave the request unanswered: the page would wait out its timeout. */
            const body = get ? get() : null;
            /* ★★★ U+2028 AND U+2029 ARE LEGAL IN JSON AND ILLEGAL RAW IN JAVASCRIPT SOURCE, and
             *  this string is injected AS SOURCE. JSON.stringify does not escape them, so a single
             *  place name carrying one would produce a syntax error inside injectJavaScript —
             *  silently, since there is no console here — and exactly one map layer would vanish
             *  with nothing to find.
             *  ★ Today's pack contains none (checked, 27 files, 0 occurrences). That is luck about
             *  the DATA, not a property of the mechanism, and the next regeneration can change it. */
            const js = body === null ? 'null'
              : JSON.stringify(body)
                  .replace(new RegExp(String.fromCharCode(0x2028), 'g'), '\\u2028')
                  .replace(new RegExp(String.fromCharCode(0x2029), 'g'), '\\u2029');
            /* ★★★ CHUNKED ABOVE 256 KB. See __mdChunk: a single injection cannot carry a megabyte
             *  layer, which is why the map had sea and labels and no land for three builds.
             *  ★ The whole body is still JSON-escaped ONCE, then the escaped text is split — so a
             *    multi-byte character can never be cut in half by the boundary. */
            const CHUNK = 256 * 1024;
            if (js === 'null' || js.length <= CHUNK) {
              webRef.current?.injectJavaScript(
                `window.__mdDeliver&&window.__mdDeliver(${JSON.stringify(m.id)},${js});true;`,
              );
            } else {
              const n = Math.ceil(js.length / CHUNK);
              for (let i = 0; i < n; i++) {
                const part = js.slice(i * CHUNK, (i + 1) * CHUNK);
                webRef.current?.injectJavaScript(
                  `window.__mdChunk&&window.__mdChunk(${JSON.stringify(m.id)},${i},${n},${
                    JSON.stringify(part)});true;`,
                );
              }
            }
  };

  /* ★★ 12-15 THE NATIVE MAPS' PROPS ARE THE SAME OBJECTS WHILE THEIR VALUES ARE (the maps are React.memo): this host renders
   *  for many reasons that are not the map's (the screen's own state), and every one re-rendered the whole map with new
   *  callbacks, a new receiver, new scope / filter objects. The callbacks forward to this render's own functions. */
  const nativeFns = useRef<Record<string, (...a: any[]) => any>>({});   // eslint-disable-line @typescript-eslint/no-explicit-any
  nativeFns.current = {
    trail: (k: string) => trkRef.current?.trail(k) ?? Promise.resolve([]),
    msg: (m: Record<string, unknown>) => onWebMessage({ nativeEvent: { data: JSON.stringify(m) } }),
    // ★ the card room replayed too: the MAP CARDS no longer wait for a page, so they may have said it before the map was up
    readyTrk: () => { const a = lastCardsArea.current; if (a) nativeRef.current?.call('__cardsArea', ...a); trkFootprint(trkListW.current, trkListH.current); if (trkRef.current?.focus) trkFocus(trkRef.current.focus); },
    readyOther: () => { const a = lastCardsArea.current, f = lastAmListWH.current; if (a) nativeRef.current?.call('__cardsArea', ...a); if (f) nativeRef.current?.call('__amListWH', ...f); },
    failTrk: (why: string) => { nativeFailedWhy = why || 'failed'; noteFault('map-native', 'fail', null, why); setNativeCard(null); setNativeFail(nativeFailedWhy); },
    failOther: (why: string) => { nativeFailedWhy = why || 'failed'; noteFault('map-native', 'fail', null, why); setNativeFail(nativeFailedWhy); },
    slow: () => { const t = stepDown(tierNow); sessionTier = t; if (t !== tierNow) setTierNow(t); },
  };
  const nativeCb = useMemo(() => {
    const f = (n: string) => (...a: unknown[]) => nativeFns.current[n](...a);
    return { trail: f('trail'), msg: f('msg'), readyTrk: f('readyTrk'), readyOther: f('readyOther'), failTrk: f('failTrk'), failOther: f('failOther'), slow: f('slow') };
  }, []);
  const nativeRx = useMemo(() => (rxLat || rxLon ? { lat: rxLat as number, lon: rxLon as number } : null), [rxLat, rxLon]);
  const nativeInsets = useMemo(() => ({ top: safeInsets?.top ?? 0, bottom: safeInsets?.bottom ?? 0, left: safeInsets?.left ?? 0, right: safeInsets?.right ?? 0 }),
                               [safeInsets?.top, safeInsets?.bottom, safeInsets?.left, safeInsets?.right]);
  const nativeFams = useMemo(() => amFams.map((m) => m.toUpperCase()), [amFams]);
  const nativeScope = useMemo(() => (kind === 'digi' ? { mine: amSc.mine, others: amSc.others, t0: amSc.t0 } : { mine: '', others: true, t0: 0 }), [kind, amSc.mine, amSc.others, amSc.t0]);
  const nativeShow = useMemo(() => (kind === 'digi' ? amShow : { spots: true, aprs: true, mesh: true, beacons: true }), [kind, amShow]);
  const nativeOff = useMemo(() => (kind === 'digi' && amOn ? { band: [...amBandOff], mode: [...amModeOff] } : { band: [] as string[], mode: [] as string[] }), [kind, amOn, amBandOff, amModeOff]);
  const nativeRemote = useMemo(() => (local ? null : { wsBase: wsBaseOverride && local ? wsBaseOverride : baseUrl.replace(/\/+$/, '').replace(/^http/, 'ws'), uuid: sessionUuid, baseUrl }),
                               [local, wsBaseOverride, baseUrl, sessionUuid]);

  if (!visible || !kind) return null;

  return (
    <Modal
      visible
      transparent={false}
      animationType={leaveServer ? 'none' : 'slide'}   /* ★★★ beta96 a map-locked radio: straight to the map, no slide over a radio screen */
      onRequestClose={onBackPress}
      supportedOrientations={['portrait', 'portrait-upside-down', 'landscape-left', 'landscape-right']}
    >
      {/* ★ A Modal is its own native root: the Mac's pinch detector below needs a gesture root inside it. */}
      <MacRoot style={mo.root} onLayout={onRootLayout}>
        <SafeAreaProvider style={StyleSheet.absoluteFill} pointerEvents="none"><InsetsProbe on={setOwnInsets} /></SafeAreaProvider>
        {/* ★ Until the pack is unpacked and the page written there is nothing to show. A WebView
            pointed at a file that does not exist yet renders a blank white document, which is
            indistinguishable from the map being broken. */}
        {packError ? (
          <View style={{ flex: 1, alignItems: 'center', justifyContent: 'center', padding: 24 }}>
            <Text style={{ color: '#ffb0b0', fontSize: 12, textAlign: 'center' }}>
              {'The map could not be prepared on this device.\n' + packError}
            </Text>
          </View>
        ) : useNative && nativeMod ? (nativePrefsNow ? (
          /* ★★★ 12-14 THE NATIVE TRACK MAP (12-15: every track kind) — no WebView, no page, no JSON pushes: the items and the NDB
           *  feed as props. ★ Keyed on the kind: a mode changed under the open map is a new map, as the WebView's new page was. */
          <View style={mo.web}>
            <nativeMod.default key={kind} ref={nativeRef} kind={kind as TrackKind} items={nativeItems} rx={nativeRx}
              profile={trk?.profile} imageBase={local ? null : (radioUrl || baseUrl).replace(/\/+$/, '') + '/adsb/'}
              adsbPrefs={nativePrefsNow} ndb={nativeNdb} tier={tierParams(tierNow)} insets={nativeInsets}
              trail={nativeCb.trail as (k: string) => Promise<[number, number][]>} onMessage={nativeCb.msg}
              onCard={setNativeCard} onBudget={setNativeBudget}
              onReady={nativeCb.readyTrk} onFail={nativeCb.failTrk} onSlow={nativeCb.slow} />
          </View>
        ) : null) : useNativeSpot && spotMod ? (
          /* ★★★ 12-15 THE SPOT MAPS NATIVE (AMATEUR / DIGI, CW): what the page was pushed comes as props; the page's calls and
           *  messages are the same (pageCall / onWebMessage). Keyed on the kind and the receiver, as the page was rebuilt. */
          <View style={mo.web}>
            <spotMod.default key={`${kind}|${local ? 'l' : 'r'}|${baseUrl}`} ref={nativeRef} kind={kind as 'digi' | 'cw'}
              remote={nativeRemote}
              pushed={local ? spots ?? null : null} rx={nativeRx}
              fams={nativeFams} storeWin={kind === 'digi' && !!storeWindows} win={kind === 'digi' && storeWindows ? (amSc.t0 ? 'all' : digiWinShown) : null}
              aprs={kind === 'digi' ? (aprsPoints as unknown[] | undefined) ?? null : null} aprsFocus={kind === 'digi' ? String(aprsFocus || '') : ''}
              amateur={kind === 'digi' ? amateur ?? null : null} overlay={kind === 'digi' ? digiOverlay ?? null : null}
              radios={kind === 'digi' ? (digiRadios as Array<{ id: string; name?: string }> | null | undefined) ?? null : null}
              scope={nativeScope} show={nativeShow} off={nativeOff}
              msgsOk={amOn} tier={tierParams(tierNow)}
              onMessage={nativeCb.msg} onBudget={setNativeBudget}
              onReady={nativeCb.readyOther} onFail={nativeCb.failOther} onSlow={nativeCb.slow} />
          </View>
        ) : useNativeHfdl && hfdlMod ? (
          /* ★★★ 12-15 THE HFDL MAP NATIVE: React Native polls the addon (the page's hostFetch) — the same calls and messages */
          <View style={mo.web}>
            <hfdlMod.default key={baseUrl} ref={nativeRef} baseUrl={baseUrl} rx={nativeRx}
              inkRgb={ink.x} insets={nativeInsets} tier={tierParams(tierNow)}
              onMessage={nativeCb.msg} onBudget={setNativeBudget}
              onReady={nativeCb.readyOther} onFail={nativeCb.failOther} onSlow={nativeCb.slow} />
          </View>
        ) : !pageUri ? null : (
        <MacPinch webRef={webRef}>
        <WebView
          /* ★★★ beta96 a new page (another kind, another opening) is a NEW WebView — see `page` above */
          key={shownPage?.id ?? 0}
          ref={webRef}
          // baseUrl gives the document the INSTANCE's origin so in-page
          // fetches (/addon/hfdl/*, /api/*) are same-origin — CORS is a
          // per-instance ubersdr config flag (Server.EnableCORS) and most
          // instances have it off, which silently killed the HFDL polls
          // (digi/CW maps survived because WebSockets bypass CORS).
          /* ★★★ A FILE ON DISK, NOT AN HTML STRING WITH A REMOTE BASE. See the note beside
           *  pageUri: this is what lets the renderer read its layers off the filesystem instead
           *  of pulling them a round trip at a time over the bridge. The instance is still
           *  reached — by React Native, through hostFetch — so nothing is lost by leaving its
           *  origin behind, and CORS stops applying at all.
           *  ★ allowFileAccess / allowFileAccessFromFileURLs are what let a file:// document read
           *    its siblings; without them the page loads and every layer 404s silently, which is
           *    the failure this whole rework is trying to stop happening quietly. */
          source={{ uri: pageUri as string }}
          /* ★★★ allowingReadAccessToURL IS THE iOS HALF, AND I SHIPPED WITHOUT IT. The three
           *  props below are ANDROID settings; on iOS WKWebView will load the file you point it
           *  at and refuse to read its SIBLINGS unless the enclosing directory is granted here.
           *  So the page came up, the sea drew, the small label files squeaked through on the
           *  bridge fallback and every large layer — tier0-cover, tier1-cover, megabytes each —
           *  died on the fallback's timeout. Stuart saw exactly that: "no map, just sea", then
           *  "I see labels for continents".
           *  ★ The grant is the page's own directory, nothing wider: the pack sits beside it. */
          allowingReadAccessToURL={(pageUri || '').replace(/\/[^/]*$/, '/')}
          allowFileAccess
          allowFileAccessFromFileURLs
          /* ★★★ allowUniversalAccessFromFileURLs IS GONE (security, 2026-10-03). It let this file:// page read
           *  ANY origin without CORS — nothing here needs it: the layers are siblings on disk (the file-URL
           *  grant above), the instance is fetched by React Native (hostFetch), and the spot WebSocket is not
           *  subject to CORS at all. allowFileAccess + allowFileAccessFromFileURLs STAY: without them every
           *  sibling layer read fails (see the note above).
           *  ★ originWhitelist stays '*' ON PURPOSE: react-native-webview hands any URL that fails the whitelist
           *    straight to the OS (Linking.openURL) — tel:, sms:, other apps' schemes. The filter is
           *    onShouldStartLoadWithRequest instead: the page itself (file:) loads, a tapped http(s) link (the
           *    map attribution) opens in the browser, and everything else is refused. */
          originWhitelist={['*']}
          onShouldStartLoadWithRequest={(req) => {
            const u = String(req?.url || '');
            if (/^(file:|about:blank|blob:|data:)/i.test(u)) return true;
            if (/^https?:\/\//i.test(u)) { Linking.openURL(u).catch(() => {}); }
            return false;
          }}
          style={mo.web}
          javaScriptEnabled
          /* ★★★ INSPECTABLE, BECAUSE FOUR BUILDS WENT ON GUESSES ABOUT WHAT THIS WEBVIEW WAS DOING.
           *  Permissions, a relative dataBase, a read-access URL, chunked delivery — each shipped,
           *  each plausible, none confirmed, because nothing could SEE the page. Meanwhile the one
           *  attempt at visibility (an on-screen error box in 335) wrapped console.error and logged
           *  per redraw, hard-locking the app: the diagnostic cost more than the bug.
           *  ★★ This is the cheap version of the same thing. It costs nothing at runtime, shows the
           *     user nothing, and lets Safari's Develop menu attach to the WebView on macOS and iOS
           *     — real console, real network, real answers instead of another plausible theory.
           *  ★★ DEV BUILDS ONLY (security, 2026-10-03): inspectable in a release build lets anyone holding
           *    the device attach to a page that can read files. A dev build still gets the whole console. */
          webviewDebuggingEnabled={__DEV__}
          /* ★★ IF THE OS KILLS THE PAGE ANYWAY, BRING IT BACK. WKWebView's content process can be
           *  reclaimed under memory pressure (and Android's renderer likewise), which leaves a blank
           *  white map that nothing ever redraws. Reloading restarts it on the floor it can afford. */
          onContentProcessDidTerminate={() => webRef.current?.reload()}
          onRenderProcessGone={() => { webRef.current?.reload(); }}
          domStorageEnabled
          allowsInlineMediaPlayback
          setSupportMultipleWindows={false}
          onLoadEnd={() => { injected.current = new Set(); pushSafeInsets(); pushAmCardOk(); pushSpots(spots); pushAprs(); pushAm(); pushOverlay(); pushNdb();
                             if (kind === 'digi') { pushWin(digiWinShown); pushTotals(); pushOff(); }
                             if (isTrkKind) { pushTrk(trkRef.current?.items); trkFootprint(trkListW.current, trkListH.current);
                                              // ★★ b102 the basemap profile too: the open-time injection reached a page not yet loaded
                                              if (trkRef.current?.profile) webRef.current?.injectJavaScript(`window.__trkProfile&&window.__trkProfile(${JSON.stringify(trkRef.current.profile)});true;`);
                                              if (trkRef.current?.focus) trkFocus(trkRef.current.focus); } }}
          onMessage={onWebMessage}
        />
        </MacPinch>
        )}
        {/* ★★★ b102 (GitHub #77) the server's High Detail Maps are being streamed — said once, briefly, out of the way */}
        {srvDetailHint && !glNote && !packError && !!pageUri && (
          <View pointerEvents="none" style={{ position: 'absolute', left: 12, right: 12, bottom: (safeInsets?.bottom ?? 0) + 56,
                                              alignItems: 'center' }}>
            <Text style={{ color: '#ffd9a0', fontSize: 12, textAlign: 'center', backgroundColor: 'rgba(0,0,0,0.72)',
                           paddingHorizontal: 10, paddingVertical: 6, borderRadius: 6, overflow: 'hidden' }}>
              {'This server has High Detail Maps — streaming them. For offline use, download them to this phone at the foot of the server list.'}
            </Text>
          </View>
        )}
        {/* ★★★ b96-satgrace the GPU basemap could not start — said on the map, never only in a console (glfail) */}
        {!!glNote && !packError && !!pageUri && (
          <View pointerEvents="none" style={{ position: 'absolute', left: 12, right: 12, bottom: (safeInsets?.bottom ?? 0) + 56,
                                              alignItems: 'center' }}>
            <Text style={{ color: '#ffd9a0', fontSize: 12, textAlign: 'center', backgroundColor: 'rgba(0,0,0,0.72)',
                           paddingHorizontal: 10, paddingVertical: 6, borderRadius: 6, overflow: 'hidden' }}>
              {glNote}
            </Text>
          </View>
        )}
        {/* ★★★ beta97 THE OTHER MAPS ON THE MAP CARDS — the on-device FT8 map, an UberSDR's spots / CW / HFDL maps: the ✕, LAYERS
            (SPOTS · APRS where both), STATS (the spots' numbers), MAP CONTROLS (TIME, MODE, BAND, AUTO / FIT — HFDL's AUTO is
            SNAP —, ⌖, the KEY), the LIST (the page's rows), RATE (spots a minute). No SERVERS / TUNE / CHAT / waterfall: none of
            them holds the radio. */}
        {!isTrkKind && !amCards && (!!pageUri || nativeChromeOk) && !packError && (kind === 'digi' || kind === 'cw' || kind === 'hfdl') && (() => {
          const spotsKind = kind === 'digi' || kind === 'cw';
          const aprsN = kind === 'digi' ? (aprsPoints ?? []).length : 0;
          const layers: MapLayerRow[] = kind === 'digi' && aprsN > 0 ? [
            { id: 'spots', label: 'SPOTS', words: 'Spots on the map', n: pageRows.length, colour: AM_LAYER_COLOUR.spots },
            { id: 'aprs', label: 'APRS', words: 'APRS stations on the map', n: aprsN, colour: AM_LAYER_COLOUR.aprs }] : [];
          const ages = kind === 'digi' ? SPOT_AGES_DIGI : kind === 'cw' ? SPOT_AGES_CW : [];
          const now = Date.now();
          const perMin = spotsKind ? pageRows.filter((x) => now - x.t < 60_000).length : 0;
          // ★★★ 12-15 the native CW map gives its numbers to STATS too (the page's own 📊 sheet is gone with the page)
          const secs = kind === 'digi' || (kind === 'cw' && useNativeSpot) ? amStatsSections(amStats) : [];
          return (
            <MapChrome visible winW={winW} winH={winH} insets={safeInsets ?? { top: 0, bottom: 0, left: 0, right: 0 }}
              exit={{ label: 'CLOSE MAP', words: only ? `Close the map \u2014 ${only}, and the mode carries on` : 'Close the map', locked: false, onPress: closeGuarded }}
              servers={null} tune={null} chat={null} shared={null} lockWhy="" onLocked={() => {}} health={null} time={null} wf={null}
              layers={layers.length ? { rows: layers, toggled: amShow as unknown as Record<string, boolean>, onToggle: (id, on) => setAmShow((cur) => ({ ...cur, [id as AmLayer]: on })),
                fam: layers.filter((r) => (amShow as unknown as Record<string, boolean>)[r.id] !== false && (r.n ?? 0) > 0)
                  .map((r) => ({ glyph: AM_CHIP_GLYPH[r.id] ?? 'spots', n: r.n ?? 0, colour: r.colour ?? '#5BE36B', words: `${r.n} ${r.words}` })) } : null}
              stats={secs.length ? { sections: secs, onPick: (k) => { if (k) pageCall('__pageFocus', k.replace(/^spot:/, '')); } } : null}
              map={{ ctl: cardsCtl, onCtl: (k) => pageCall('__cardsCtl', k),
                     ranges: ages.length ? ages : undefined, range: spotAge || ages.find((a) => a.def)?.id, onRange: (id) => { setSpotAge(id); pageCall('__digiSet', 'age', id); },
                     keyOn: spotKeyOn, onKey: (on) => { setSpotKeyOn(on); pageCall('__cardsKey', on); }, keyItems: legendItems, onKeyCheck: (i) => pageCall('__legCheck', i), credits: { on: creditsOn, onToggle: () => pageCall('__credits') },
                     /* ★★★ HFDL: AUTO follows the latest flight (SNAP) — said so wherever it shows */
                     autoFollow: kind === 'hfdl',
                     /* ★★★ the receiver's place unknown (an on-device map at 0,0): SET MY LOCATION, here — never a button in the page */
                     setLocation: local && onPickCity && !(rxLat || rxLon) ? onPickCity : undefined,
                     extra: spotsKind ? <AmFilters modes={kind === 'digi' ? spotsListModes(spotModes && spotModes.length ? spotModes : Object.keys(DIGI_MODE_STYLE)) : null} radios={null}
                                                   value={spotFilter} onChange={(k, v) => { setSpotFilter((cur) => ({ ...cur, [k]: v })); pageCall('__digiSet', k, v); }} /> : undefined }}
              rate={spotsKind && perMin > 0 ? rateRows({ mine: { name: kind === 'cw' ? 'CW SPOTS' : 'SPOTS', perMin, words: 'Spots a minute' } }) : []}
              list={{ rows: amSortRows(pageRowsAsTrack(pageRows), spotSort), empty: kind === 'hfdl' ? 'Waiting for aircraft with a position\u2026' : 'Waiting for spots\u2026',
                      // ★★★ 11-30 every row the page sent (up to this device's ceiling — then "N of M"), a page of 100 drawn
                      noun: kind === 'hfdl' ? 'aircraft' : 'spots', more: shownOfWords(pageRows.length, pageRowsN, kind === 'hfdl' ? 'aircraft' : 'spots'),
                      sort: spotSort, onSort: (x) => setSpotSort(x === 'nearest' ? 'nearest' : 'latest'),
                      selected: null, onPick: (row) => pageCall('__pageFocus', row.key) }}
              scale={cardsMpp > 0 ? { mpp: cardsMpp, nm: kind === 'hfdl' } : null}
              onZoom={(d) => pageCall('__cardsZoom', d)}
              mapTapSeq={mapTapSeq} onBrTop={(px) => pageCall('__cardsBr', px)}
              onItemCardArea={(a) => pageCall('__cardsArea', Math.round(a.top), Math.round(a.right), Math.round(a.bottom), Math.round(a.left))}
              itemOpen={itemCardOpen} onItemShut={() => pageCall('__cardShut')}
              onFootprint={(w, h) => pageCall('__amListWH', Math.round(w), Math.round(h), Math.round((safeInsets?.left ?? 0) + w))} />
          );
        })()}
        {/* ★★★ beta97 THE AMATEUR MAP ON THE MAP CARDS (the web's b97-maps-port): LAYERS · STATS · MAP CONTROLS · LIST · RATE · ✕ */}
        {amCards && !!amList && (!!pageUri || nativeChromeOk) && !packError && (
          <MapChrome visible winW={winW} winH={winH} insets={safeInsets ?? { top: 0, bottom: 0, left: 0, right: 0 }}
            exit={{ label: 'CLOSE MAP', words: 'Close the map', locked: false, onPress: closeGuarded }}
            servers={null} tune={null} chat={null} shared={null} lockWhy="" onLocked={() => {}} health={null} time={null} wf={null}
            layers={amLayerSet?.chip ? { rows: amLayers, toggled: amShow as unknown as Record<string, boolean>, onToggle: (id, on) => setAmShow((cur) => ({ ...cur, [id as AmLayer]: on })),
                                             // ★★ 12-14 the chip = each shown layer's mark + count, as the web's setLayerSummary (it fell back to an
                                             //   AIRCRAFT on this map — Stuart: "should be something related to the map")
                                             fam: amLayers.filter((r) => (amShow as unknown as Record<string, boolean>)[r.id] !== false && (r.n ?? 0) > 0)
                                               .map((r) => ({ glyph: AM_CHIP_GLYPH[r.id] ?? 'spots', n: r.n ?? 0, colour: r.colour ?? '#5BE36B', words: `${r.n} ${r.words}` })) } : null}
            stats={amStatsWeb.length ? { sections: amStatsWeb, onPick: amStatsPick } : null}
            notice={amEmptyNote ? { title: 'NO STATIONS', text: amEmptyNote } : null}
            map={{ ctl: cardsCtl, onCtl: (k) => pageCall('__cardsCtl', k),
                   ranges: [...DIGI_WINDOWS, ...(amateur ? [SESSION_RANGE] : [])], range: amSess ? SESSION_ID : digiWinShown,
                   onRange: (id) => {
                     if (id === SESSION_ID) { if (amSess) return; setAmSess(true); const w = sessionWindow(amT0, Math.floor(Date.now() / 1000)); pushWin(w === 'all' ? 'all' : w); onDigiWindow?.(w); return; }
                     setAmSess(false); setDigiWinShown(id); pushWin(id); onDigiWindow?.(id);
                   },
                   sources: amScope?.offered ? [{ id: 'others', name: OTHER_RADIOS_LABEL, what: OTHER_RADIOS_WORDS, on: amScope.others }] : undefined,
                   onSource: () => amScope?.onOthers(!amScope.others),
                   keyOn: amKeyOn, onKey: (on) => { setAmKeyOn(on); pageCall('__cardsKey', on); }, keyItems: legendItems, onKeyCheck: (i) => pageCall('__legCheck', i), credits: { on: creditsOn, onToggle: () => pageCall('__credits') },
                   setLocation: local && onPickCity && !(rxLat || rxLon) ? onPickCity : undefined,   // ★★★ SET MY LOCATION — the page draws no button of its own
                   /* ★★★ b101 BAND and MODE: a chip each, ALL at the head (the web's); RADIO as before */
                   extra: <>
                     <AmFacetRow title="BAND" facets={amFacetsNow.bands} off={amBandOff} onAll={() => amFiltSet(facetAllFlip(amFacetsNow.bands, amBandOff), amModeOff)}
                                 onFlip={(id) => amFiltSet(facetFlip(amBandOff, id), amModeOff)} />
                     <AmFacetRow title="MODE" facets={amFacetsNow.modes} off={amModeOff} onAll={() => amFiltSet(amBandOff, facetAllFlip(amFacetsNow.modes, amModeOff))}
                                 onFlip={(id) => amFiltSet(amBandOff, facetFlip(amModeOff, id))} />
                     <AmFilters modes={null} band={false} radios={amRadiosOffered}
                                value={amFilter} onChange={(k, v) => { setAmFilter((cur) => ({ ...cur, [k]: v })); pageCall('__digiSet', k, v); }} />
                     {/* ★★ 12-14 the web's notes and clock under MAP CONTROLS' own */}
                     <AmCtlFoot notes={amMapNotes({ othersOff: !!amScope?.offered && !amScope.others, sessionT0: amSc.t0 })} />
                   </> }}
            rate={amRate}
            list={{ ...amListIn!, onKey: dmKey, tabs: amListIn!.tabs ?? amList.tabs, tab: amLive && skOk ? 'live' : amList.tab, onTab: (id) => { setAmPick(id as AmLayer | 'messages'); },
                    selected: amSel,
                    /* ★★★ b101 a SPOTS row: its station's card (and its messages follow it), the map centred on it */
                    onPick: (row) => { if (!row.key.startsWith('noloc:')) amFocus(row.key); if (amList.tab === 'spots') amOpenStation(row.name, false, true); },   // ★★★ 12-18 a no-locator row: its card, nothing to fly to
                    card: amCardEl,
                    route: amSel && amateur?.mesh.some((x) => x.key === amSel && !!x.rt) ? { name: amateur.mesh.find((x) => x.key === amSel)?.name ?? '', on: amRouteKey === amSel, heard: amateur.mesh.find((x) => x.key === amSel)?.rt?.label === 'HEARD BY' } : null,
                    onRoute: () => { if (amSel) pageCall('__amRoute', String(amSel).slice(0, 120)); } }}
            scale={cardsMpp > 0 ? { mpp: cardsMpp, nm: false } : null}
            onZoom={(d) => pageCall('__cardsZoom', d)}
            mapTapSeq={mapTapSeq} onBrTop={(px) => pageCall('__cardsBr', px)}
            onItemCardArea={(a) => pageCall('__cardsArea', Math.round(a.top), Math.round(a.right), Math.round(a.bottom), Math.round(a.left))}
            itemOpen={itemCardOpen} onItemShut={() => pageCall('__cardShut')}
            onFootprint={(w, h) => pageCall('__amListWH', Math.round(w), Math.round(h), Math.round((safeInsets?.left ?? 0) + w))} />
        )}
        {/* ★★★ beta97 THE MAP CONTROL CARDS (MapChrome) — every track map's chrome: the ✕, SERVERS, TUNE, LAYERS, STATS,
            MAP, CHAT, RATE, HEALTH / TIME, the pill, LIST and the bottom-right group. One pad order. */}
        {isTrkKind && !!trk && (!!pageUri || nativeChromeOk) && !packError && (
          <MapCardsHost kind={kind} trk={trk} cards={cards ?? null} only={only} shared={shared ?? null} tune={tune ?? null}
                        lockWhy={dialLock?.why ?? ''} onLocked={(why) => dialLock?.onDialLocked(why)} exitLocked={exitLocked} onExit={closeGuarded} leaveServer={leaveServer}
                        winW={winW} winH={winH} insets={safeInsets ?? { top: 0, bottom: 0, left: 0, right: 0 }} ink={ink}
                        ctl={cardsCtl} mpp={cardsMpp} mapTapSeq={mapTapSeq} legendItems={legendItems} creditsOn={creditsOn} pageCall={pageCall} onFootprint={trkFootprint}
                        selected={trkSel} onFocus={trkFocus} itemOpen={itemCardOpen}
                        card={useNative && nativeCard ? { ...nativeCard, onClose: () => { pageCall('__trkSelect', null); setNativeCard(null); } } : null}
                        budget={useNative ? nativeBudget : ''} noWf={useNative && !tierParams(tierNow).wfDrawer}
                        route={kind === 'ism' && trkSel && trk.items.some((it) => it.key === trkSel && !!(it as { _rt?: unknown })._rt)
                          ? { name: String(trk.items.find((it) => it.key === trkSel)?._lb ?? ''), on: trkRouteKey === trkSel,
                              heard: (trk.items.find((it) => it.key === trkSel) as { _rt?: { label?: string } } | undefined)?._rt?.label === 'HEARD BY' } : null}
                        onRoute={() => { if (trkSel) pageCall('__trkRoute', trkSel); }}
                        adsb={adsbLive && trk.tab === 'aircraft' ? {
                          aircraft: adsbList ?? [], started: !!adsbStarted,
                          onFocus: (hex: string) => trkFocus(`adsb:${hex}`),
                          selected: trkSel && trkSel.startsWith('adsb:') ? trkSel.slice(5) : null,
                          logoBase: local ? null : (radioUrl || baseUrl).replace(/\/+$/, '') + '/adsb/',
                        } : null}
                        adsbGain={adsbLive ? adsbGain ?? null : null} adsbCapture={adsbLive ? adsbCapture ?? null : null} feedWarn={kind === 'airsea' ? adsbFeedWarn ?? '' : ''}
                        ndb={ndbLive && trk.tab === 'navaids' && ndb ? {
                          ndb, selected: ndbSel, onSelect: (id: number) => ndbChoose(id, true),
                          prefs: ndbPrefs ?? parseNdbMapPrefs(null), onPrefs: ndbSetPrefs,
                        } : null} />
        )}
        {disconnected && !ignored && (
          <View style={mo.discWrap} pointerEvents="box-none">
            <NavCard name="map disconnected" onBack={() => setIgnored(true)}>
            <View style={mo.discCard}>
              <Text style={mo.discTitle}>Receiver disconnected</Text>
              <Text style={mo.discBody}>The server dropped the connection — spots have stopped. You can stay on the map (already-plotted spots remain) or reconnect.</Text>
              <View style={mo.discRow}>
                <CardKey ringColor="#ffffff" style={[mo.discBtn, mo.discBtnAlt]} onPress={() => onBackToList?.()} activeOpacity={0.85}>
                  <Text style={mo.discBtnAltTxt}>Back to list</Text>
                </CardKey>
                <CardKey preferred ringColor="#ffffff" style={mo.discBtn} onPress={() => { setIgnored(true); onRetry?.(); }} activeOpacity={0.85}>
                  <Text style={mo.discBtnTxt}>Retry</Text>
                </CardKey>
                <CardKey ringColor="#ffffff" style={[mo.discBtn, mo.discBtnAlt]} onPress={() => setIgnored(true)} activeOpacity={0.85}>
                  <Text style={mo.discBtnAltTxt}>Ignore</Text>
                </CardKey>
              </View>
            </View>
            </NavCard>
          </View>
        )}
        {overlay}
      </MacRoot>
    </Modal>
  );
}

/* ★★★ beta97 THE MAP CONTROL CARDS' HOST — every track map (the AIR & SEA map in every state, the ISM maps, NAVTEX, DSC,
 *  APRS …): the map's own facts (`trk`, the ADS-B and NDB bodies, the page's camera state) and the screen's (`cards`) into
 *  MapChrome. Its own component so the list bodies' hooks run only while a track map is up. */
/** The ✕'s words where the screen gives none: the modes whose map IS the mode (EXIT gives the receiver back) — the old bar's keys. */
const TRK_EXIT: Partial<Record<MapKind, string>> = { ais: 'EXIT AIS', sondes: 'EXIT SONDES', vormap: 'EXIT VOR MAP' };
const TRK_TITLE_WORDS: Partial<Record<MapKind, string>> = { aprs: 'Close the map — the APRS decoder carries on', dsc: 'Close the map — the DSC decoder carries on',
  ism: 'Close the map — ISM carries on', avdata: 'Close the map — the aircraft datalink carries on' };
function MapCardsHost(p: {
  kind: MapKind; trk: NonNullable<MapOverlayProps['trk']>; cards: MapCardsIn | null; only?: string; shared: MapSharedProps | null; tune: MapTuneProps | null;
  lockWhy: string; onLocked: (why: string) => void; exitLocked: boolean; onExit: () => void;
  /** ★★★ beta96 a map-locked radio (mapExit): the ✕ reads LEAVE SERVER and its onExit leaves the server */
  leaveServer?: boolean;
  winW: number; winH: number; insets: { top: number; bottom: number; left: number; right: number }; ink: { x: string; k: string; kt: string };
  ctl: MapCtlState; mpp: number; mapTapSeq: number; legendItems: LegendItem[]; creditsOn: boolean; pageCall: (fn: string, ...args: unknown[]) => void; onFootprint: (w: number, h: number) => void;
  selected: string | null; onFocus: (key: string) => void;
  route: { name: string; on: boolean; heard?: boolean } | null; onRoute: () => void;
  adsb: AdsbBodyInput | null; adsbGain: MapOverlayProps['adsbGain'] | null; adsbCapture: { short: string; rest: string } | null; feedWarn: string;
  ndb: NdbBodyInput | null;
  /** ★★★ 12-14 the native map's item card (MapChrome's host card), "N of M on the map", and no waterfall drawer (low tier) */
  card?: (NativeCard & { onClose: () => void }) | null; budget?: string; noWf?: boolean;
  /** ★★★ 12-15 the map's own item card is open (the fold rule) */
  itemOpen?: boolean;
}) {
  probeRender('MapCardsHost');   // ★ dev only (mapProbe)
  const t = p.trk;
  const listW = p.winW < 600 ? p.winW : Math.max(420, Math.min(640, p.winW * 0.3));
  const ab = useAdsbBody(p.adsb, p.ink, listW);
  const nb = useNdbBody(p.ndb, p.ink, p.insets, p.winW);
  const [keyOn, setKeyOn] = useState(false);
  // ── ★★★ FIT TO (the AIR & SEA map): the viewer's pick, remembered on this device; else the default layer ──
  const [fitPick, setFitPick] = useState('');
  useEffect(() => { AsyncStorage.getItem('lsv_map_fit_to').then((v) => { if (v && /^[a-z]{2,10}$/.test(v)) setFitPick(v); }).catch(() => {}); }, []);
  const fit = useMemo(() => (p.kind === 'airsea' ? fitGroups(t.items as never, fitPick, fitMainOf(t.fitMode ?? ''), fitDefault) : null), [p.kind, t.items, fitPick, t.fitMode]);
  useEffect(() => { if (fit) p.pageCall('__cardsFitTo', fit.use); }, [fit?.use]);   // eslint-disable-line react-hooks/exhaustive-deps
  // ★ the credits' (i) sits just above the bottom-right group (? · scale · [− +]): its height by the layout (mapChrome br)
  /* ★★★ beta97 the credits sit just above the bottom-right group: MapChrome measures the group and tells the page (onBrTop) */
  const [note, setNote] = useState('');
  const noteT = useRef<ReturnType<typeof setTimeout> | null>(null);
  useEffect(() => () => { if (noteT.current) clearTimeout(noteT.current); }, []);
  // ── LAYERS: the SHOW toggles with their counts and LIVE (this radio's own layers) ──
  const layerRows: MapLayerRow[] = (t.toggles ?? []).map((x) => ({ id: x.id, label: x.label.replace(/^●\s*/, ''), words: x.words, n: x.n, colour: x.colour,
    live: x.live ?? /^●/.test(x.label), others: x.others, group: x.group, nOther: x.nOther, nPos: x.nPos }));
  const fam = layerFamilies(layerRows, t.toggled ?? {}).map((f) => ({ glyph: f.glyph as ModeIconName | 'mesh' | 'meshtastic', n: f.n, colour: f.colour, pos: f.pos, words: f.words }));   // ★★ b101 + its words ("(N AIS, M DSC)")
  // ── TUNE: the modes (2+), the one-row gain (ADS-B live: the server's ramp), the live mode's facts ──
  const g = p.adsbGain;
  const gain: GainRow = g ? adsbGainRow(g.view, false) : p.cards?.gain ?? { kind: 'none', more: false };
  const gainH = g ? {
    onAgc: (on: boolean) => { if (on) g.onAuto(); else if (g.view) g.onSet(g.steps[g.view.idx] ?? 0); },
    onSet: (i: number) => g.onSet(g.steps[i] ?? 0),
  } : p.cards?.gainH ?? { onAgc: () => {}, onSet: () => {} };
  const facts = [p.adsbCapture ? `${p.adsbCapture.short}${p.adsbCapture.rest}` : '', g?.view ? [g.view.training ? 'TRAINING' : '', g.view.note].filter(Boolean).join(' · ') : '',
                 p.cards?.facts ?? ''].filter(Boolean).join(' · ');
  const tuneRows = p.tune && tuneOffered(p.tune.rows) ? p.tune : null;   // ★★★ 12-09 one rule with the web (airSeaTune.ts)
  const tuneOn = !!tuneRows || gain.kind !== 'none' || gain.more;
  // ★★ V12 THE ONLY MODE: the ✕ closes the map and the mode carries on (CLOSE MAP), with the note in its words
  const exitLabel = p.only ? 'CLOSE MAP' : t.exitLabel ?? TRK_EXIT[p.kind] ?? 'CLOSE MAP';
  const exitWords = p.only ? `Close the map \u2014 ${p.only}, and the mode carries on`
    : t.exitWords ?? TRK_TITLE_WORDS[p.kind] ?? (/^EXIT /.test(exitLabel) ? `${exitLabel.replace(/^EXIT /, 'Exit ')} and give the receiver back` : 'Close the map');
  const pick = (r: TrackRow) => {
    if (!r.noPos) { const to = t.onPick?.(r.key); p.onFocus(typeof to === 'string' && to ? to : r.key); return; }
    setNote('Not on the map — no position heard yet.');
    if (noteT.current) clearTimeout(noteT.current);
    noteT.current = setTimeout(() => setNote(''), 2500);
  };
  const credit = !!t.credit || ab.credit;
  const foot = (
    <>
      {credit && <AircraftDataCredit ink={p.ink} />}
    </>
  );
  return (
    <>
      <MapChrome visible winW={p.winW} winH={p.winH} insets={p.insets}
        /* ★★★ beta96 a map-locked radio (mapExit): LEAVE SERVER before anything else — even the only mode's CLOSE MAP; never
           dial-locked (leaving is not tuning). onExit is SDRScreen's onClose, which leaves the server there. */
        exit={p.leaveServer ? { label: 'LEAVE SERVER', words: 'Leave this server \u2014 back to the server list. The map is this receiver\u2019s only screen', locked: false, onPress: p.onExit }
          : { label: exitLabel, words: exitWords, locked: p.exitLocked, onPress: p.onExit }}
        servers={p.cards?.servers ?? null}
        tune={tuneOn ? { rows: tuneRows?.rows ?? [], facts, onPick: tuneRows?.onPick ?? (() => {}), onRefused: tuneRows?.onRefused ?? (() => {}), gain, gainH, ask: tuneRows?.ask } : null}
        layers={layerRows.length ? { rows: layerRows, toggled: t.toggled ?? {}, onToggle: (id, on) => t.onToggle?.(id, on), fam, note: p.cards?.layersNote ?? '' } : null}   /* ★★★ 12-14 LAYERS: the warnings in force (the list's facts are the LIST's) */
        /* ★ a STATS row finds its aircraft: the live ADS-B report's are the map's `adsb:` items */
        stats={p.cards?.stats ? { ...p.cards.stats, onPick: (k: string) => { p.cards?.stats?.onPick(k); p.onFocus(p.adsb && /^a:[0-9a-f]{6}$/.test(k) ? `adsb:${k.slice(2)}` : k); } } : null}
        map={{ ctl: p.ctl, onCtl: (k) => p.pageCall('__cardsCtl', k),
               ranges: t.ranges, range: t.range,
               fitTo: fit ? { groups: fit.groups, pick: fit.use, onPick: (id: string) => { setFitPick(id); AsyncStorage.setItem('lsv_map_fit_to', id).catch(() => {}); } } : undefined,
               onRange: t.onRange ? (id) => { t.onRange?.(id); setTimeout(() => p.pageCall('__trkFit'), 400); } : undefined,
               sources: p.cards?.sources, onSource: p.cards?.onSource,
               keyOn, onKey: (on) => { setKeyOn(on); p.pageCall('__cardsKey', on); }, keyItems: p.legendItems, onKeyCheck: (i) => p.pageCall('__legCheck', i), credits: { on: p.creditsOn, onToggle: () => p.pageCall('__credits') },
               extra: nb.head, far: p.cards?.far || undefined }}   /* ★★★ 12-14 the furthest aircraft */
        chat={p.shared ? { disabled: p.shared.chatDisabled, unread: p.shared.chatUnread, onOpen: p.shared.onChat } : null}
        rate={p.cards?.rate ?? []}
        health={p.cards?.health ?? null} time={p.cards?.time ?? null}
        shared={p.shared?.line.show ? { text: p.shared.line.text, dialLocked: p.shared.line.dialLocked, why: p.shared.line.why } : null}
        lockWhy={p.lockWhy} onLocked={p.onLocked}
        list={{ rows: t.rows, extraRows: [...ab.rows, ...nb.rows], extraCount: ab.count + nb.count, order: t.order,   /* ★★★ 12-14 one aircraft list */
                empty: note || (p.adsb ? ab.empty : p.ndb ? nb.empty : t.empty), status: note || t.status,
                tabs: t.tabs, tab: t.tab, onTab: t.onTab, sort: t.sort ?? null, onSort: t.onSort, filter: t.filter, onFilterClear: t.onFilterClear,
                noun: t.noun, total: t.total != null ? t.total + ab.count + nb.count : undefined, count: t.count, more: t.more, ctx: t.ctx, beyond: t.beyond, onBeyond: t.onBeyond, fetching: t.fetching,
                safety: t.safety, note: [p.cards?.listNote, p.budget].filter(Boolean).join(' \u00b7 ') || undefined, selected: p.selected, onPick: pick, foot, route: p.route, onRoute: p.onRoute, card: p.card ?? null }}
        wf={p.noWf ? null : p.cards?.wf ?? null}
        scale={p.mpp > 0 ? { mpp: p.mpp, nm: p.kind === 'airsea' || p.kind === 'avdata' || p.kind === 'vormap' || p.kind === 'ais' || p.kind === 'navtex' || p.kind === 'dsc' } : null}
        onZoom={(d) => p.pageCall('__cardsZoom', d)}
        mapTapSeq={p.mapTapSeq} notice={feedNotice(p.feedWarn)} onBrTop={(px) => p.pageCall('__cardsBr', px)}
        onItemCardArea={(a) => p.pageCall('__cardsArea', Math.round(a.top), Math.round(a.right), Math.round(a.bottom), Math.round(a.left))}
        /* ★★★ 12-15 a selection IS its card on the track maps (the track card, the aircraft card) — and the page / native map says so too */
        itemOpen={!!p.itemOpen || !!p.selected} onItemShut={() => p.pageCall('__cardShut')}
        onFootprint={(w, h) => p.onFootprint(w, h)} />
      {nb.card}
      {nb.dialog}
    </>
  );
}

/* ★★★ beta97 the AMATEUR map's own filters in MAP CONTROLS: MODE (this server's modes), BAND, RADIO (2+ radios) — this
 *  viewer's view, never sent (the page filters what it draws: __digiSet). */
type AmFilterValue = { mode: string; band: string; radio: string };
/** ★★★ b101 the amateur map's remembered choices (this device): BAND / MODE chips off, EXPAND, LIVE; EXPLAIN is the decoder
 *  box's own key (DecoderPanel CW_PLAIN_KEY — one setting, as the web's vibe.cwPlain) */
const AM_FILT_KEY = 'lsv_digi_map_filter', DM_EXPAND_KEY = 'lsv_digi_msgs_expand', DM_EXPLAIN_KEY = 'vibe_cw_plain', AM_LIVE_KEY = 'lsv_digi_map_live';
/** ★★★ beta97 the page's own age filter on the maps off the store (the on-device FT8 / UberSDR spots, CW): MAP CONTROLS' TIME */
const SPOT_AGES_DIGI = [{ id: 'ALL', label: 'ALL', words: 'Every spot this map holds' }, { id: '2m', label: '2 MIN', words: 'Spots in the last 2 minutes', def: true },
  { id: '5m', label: '5 MIN', words: 'the last 5 minutes' }, { id: '15m', label: '15 MIN', words: 'the last 15 minutes' }, { id: '30m', label: '30 MIN', words: 'the last 30 minutes' },
  { id: '1h', label: '1 H', words: 'the last hour' }];
const SPOT_AGES_CW = [{ id: 'ALL', label: 'ALL', words: 'Every spot this map holds' }, { id: '15m', label: '15 MIN', words: 'Spots in the last 15 minutes', def: true },
  { id: '30m', label: '30 MIN', words: 'the last 30 minutes' }, { id: '1h', label: '1 H', words: 'the last hour' }, { id: '3h', label: '3 H', words: 'the last 3 hours' }];
const AM_BANDS = ['2200m', '630m', '160m', '80m', '60m', '40m', '30m', '20m', '17m', '15m', '12m', '10m', '6m', '4m', '2m', '70cm', '23cm'];
function AmFilters({ modes, radios, value, onChange, band = true }: { modes: string[] | null; radios: LogRadio[] | null; value: AmFilterValue; onChange: (k: keyof AmFilterValue, v: string) => void; band?: boolean }) {
  const row = (k: keyof AmFilterValue, title: string, opts: Array<{ id: string; label: string }>) => (
    <View style={{ paddingVertical: 4 }}>
      <Text style={mo.amFiltTitle}>{title}</Text>
      <NavRow>
        <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={{ gap: 5 }} keyboardShouldPersistTaps="handled">
          {opts.map((o) => <AmFilterKey key={o.id} label={o.label} on={value[k] === o.id} words={`${title}: ${o.label}`} onPress={() => onChange(k, o.id)} />)}
        </ScrollView>
      </NavRow>
    </View>
  );
  return (
    <>
      {!!modes && row('mode', 'MODE', [{ id: 'ALL', label: 'ALL' }, ...modes.map((m) => ({ id: m, label: m }))])}
      {band && row('band', 'BAND', [{ id: 'ALL', label: 'ALL' }, ...AM_BANDS.map((b) => ({ id: b, label: b }))])}
      {radios && radios.length >= 2 && row('radio', 'RADIO', [{ id: '', label: 'ALL' }, ...radios.map((x) => ({ id: x.id, label: x.name || x.id }))])}
    </>
  );
}
function AmFilterKey({ label, on, words, onPress }: { label: string; on: boolean; words: string; onPress: () => void }) {
  const { focused, viewRef } = useNavButton(onPress);
  const { ring } = useNavFocus();
  return (
    <TouchableOpacity ref={viewRef as never} style={[mo.amKey, on && mo.amKeyOn]} onPress={onPress} accessibilityRole="radio" accessibilityState={{ checked: on }} accessibilityLabel={words}>
      <Text style={[mo.amKeyTxt, on && { color: '#111' }]}>{label}</Text>
      <NavRing on={focused} color={ring} radius={6} />
    </TouchableOpacity>
  );
}

const mo = StyleSheet.create({
  root: { flex: 1, backgroundColor: '#0a0804' },
  web:  { flex: 1, backgroundColor: '#0a0804' },
  discWrap:  { position: 'absolute', top: 0, left: 0, right: 0, bottom: 0, alignItems: 'center', justifyContent: 'center', padding: 24 },
  discCard:  { backgroundColor: 'rgba(6,9,6,0.97)', borderWidth: 1, borderColor: 'rgba(80,200,80,0.45)',
               borderRadius: 12, padding: 18, maxWidth: 420 },
  discTitle: { color: 'rgba(120,240,120,0.95)', fontSize: 15, letterSpacing: 1, fontWeight: '600' },
  discBody:  { color: 'rgba(80,200,80,0.7)', fontSize: 12, lineHeight: 17, marginTop: 8 },
  discRow:   { flexDirection: 'row', marginTop: 16, gap: 8, justifyContent: 'flex-end', flexWrap: 'wrap' },
  discBtn:   { backgroundColor: 'rgba(80,200,80,0.9)', borderRadius: 8, paddingHorizontal: 16, paddingVertical: 9 },
  discBtnTxt:{ color: '#031003', fontSize: 13, fontWeight: '600', letterSpacing: 0.5 },
  discBtnAlt:{ backgroundColor: 'transparent', borderWidth: 1, borderColor: 'rgba(80,200,80,0.55)' },
  discBtnAltTxt: { color: 'rgba(120,240,120,0.9)', fontSize: 13, letterSpacing: 0.5 },
  amFiltTitle: { fontSize: 9.5, letterSpacing: 1.2, color: '#6f8090', paddingHorizontal: 4, paddingBottom: 3 },
  amKey:   { height: 28, minWidth: 34, paddingHorizontal: 8, borderRadius: 7, borderWidth: 1, borderColor: 'rgba(110,150,110,0.45)', alignItems: 'center', justifyContent: 'center' },
  amKeyOn: { backgroundColor: '#ffd34d', borderColor: '#ffd34d' },
  amKeyTxt:{ fontSize: 10.5, letterSpacing: 0.6, color: '#e8eef5' },
});


/* ★★ THE MAC'S TRACKPAD PINCH — see window.__vsPinch in the page. On the iPad app on a Mac a pinch reaches the WebView as
 *  neither touches nor WebKit gesture events, so the map never zoomed (Stuart, 2026-11-02: every map, the iPhone fine).
 *  React Native's gesture handler does get it: on a Mac ONLY, a Pinch around the WebView sends the scale and the focal
 *  point into the page, which zooms its map (GPU or Leaflet) around that point. Everywhere else these are plain pass-
 *  throughs and the WebView's own touch pinch is untouched. */
const MAC_PINCH = isMacHost();
/** ★★★ 12-14 reports the safe area of the provider it sits in (the map's own window) — see ownInsets */
function InsetsProbe({ on }: { on: (i: { top: number; bottom: number; left: number; right: number }) => void }) {
  const i = useSafeAreaInsets();
  useEffect(() => { on({ top: i.top, bottom: i.bottom, left: i.left, right: i.right }); }, [i.top, i.bottom, i.left, i.right]);   // eslint-disable-line react-hooks/exhaustive-deps
  return null;
}
function MacRoot({ style, children, onLayout }: { style: any; children: React.ReactNode; onLayout?: (e: LayoutChangeEvent) => void }) {
  return MAC_PINCH ? <GestureHandlerRootView style={style} onLayout={onLayout}>{children}</GestureHandlerRootView> : <View style={style} onLayout={onLayout}>{children}</View>;
}
function MacPinch({ webRef, children }: { webRef: React.RefObject<WebView | null>; children: React.ReactNode }) {
  const pinch = useMemo(() => Gesture.Pinch().runOnJS(true)
    .onBegin(() => { webRef.current?.injectJavaScript('window.__vsPinchStart&&window.__vsPinchStart();true;'); })
    .onUpdate((e) => {
      const sc = Number.isFinite(e.scale) ? e.scale : 1, x = Number.isFinite(e.focalX) ? e.focalX : 0, y = Number.isFinite(e.focalY) ? e.focalY : 0;
      webRef.current?.injectJavaScript('window.__vsPinch&&window.__vsPinch(' + sc.toFixed(4) + ',' + x.toFixed(1) + ',' + y.toFixed(1) + ');true;');
    })
    .onFinalize(() => { webRef.current?.injectJavaScript('window.__vsPinchEnd&&window.__vsPinchEnd();true;'); }), [webRef]);
  if (!MAC_PINCH) return <>{children}</>;
  return <GestureDetector gesture={pinch}><View style={{ flex: 1 }} collapsable={false}>{children}</View></GestureDetector>;
}
