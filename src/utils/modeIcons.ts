/**
 * ★★ MODE ICONS — a small CATEGORY glyph before a decoder / whole-radio mode's label, so a newcomer can tell at a
 * glance what each one is for (Stuart, 2026-10-28: "I thought AIS was aircraft because of the A but its shipping
 * related" — "makes the app a bit more visual and easy for a new person to the hobby to pick up").
 *
 * ONE SOURCE FOR BOTH CLIENTS: the app draws these with react-native-svg (components/ModeIcon.tsx) and the web client
 * as an inline <svg> string (modeIconSvg below, used by web/client/src). Monochrome, 24 × 24, stroked in the label's
 * own colour (currentColor on the web) — never a colour of their own, so every faceplate and lit state just works.
 *
 *   aircraft    ADS-B · HFDL · ACARS · VDL2         (top-down airliner — never confusable with the ship)
 *   ship        AIS · DSC · NAVTEX                  (side-on ship on the water)
 *   beacon      NDB                                 (lattice mast radiating)
 *   sensor      ISM                                 (thermometer — weather stations, sensors)
 *   aprs        APRS                                (map pin — stations and positions)
 *   tv          SSTV                                (a TV with rabbit ears — Stuart's pick)
 *   fax         WEFAX                               (fax: handset beside the body, a page on top — Stuart's pick)
 *   teleprinter RTTY                                (printer, paper out top AND bottom, no handset — Stuart's pick)
 *   morseKey    CW                                  (a straight key — Stuart's pick)
 *   keyboard    PSK · JTTY                          (keyboard-to-keyboard text modes)
 *   spots       FT8 / DIGITAL SPOTS (FT4, WSPR, JS8…)  (a globe with spots on it)
 *   broadcast   DAB
 *   clock       TIME (MSF, DCF77, WWV…)
 *   radio       the AMATEUR group's heading in the decoder panel (utils/decoderBands)
 *   map         MAP — the spots map, an OpenWebRX's map (VIEWS; was the colour 🗺 emoji, 2026-10-29)
 *   picture     FILES — an OpenWebRX's decoded pictures (VIEWS; was the colour 🖼 emoji)
 *   balloon     SONDES (RS41 radiosondes — a weather balloon with its instrument hanging below)
 *   satellite   SATELLITE (V12 — a body with two solar panels and its downlink waves)
 *   logbook     DX LOG (b101 — a bound book, ruled: "a list or a diary … to show its a logbook", Stuart 12-01)
 *   mic         FreeDV · M17 · DV ID (b101 — digital VOICE: a microphone on its stand)
 *   more        MORE… (b101 — the door to the decoders, maps and gallery: three dots)
 * DRM wears DAB's broadcast glyph (digital broadcasting).
 */

export type ModeIconName =
  | 'aircraft' | 'ship' | 'beacon' | 'sensor' | 'aprs' | 'tv' | 'fax' | 'teleprinter'
  | 'morseKey' | 'keyboard' | 'spots' | 'broadcast' | 'clock' | 'radio' | 'map' | 'picture' | 'pager' | 'balloon' | 'satellite'
  | 'meshChat' | 'meshHex' | 'meshTri' | 'meshHam' | 'paraglider'
  | 'logbook' | 'mic' | 'more'
  | 'servers' | 'list' | 'navtex' | 'zoomAuto' | 'zoomPause' | 'zoomLens' | 'noEntry' | 'nearest' | 'stats' | 'statsLine' | 'waterfall';

/** One primitive of a glyph. `fill` = solid in the label colour; otherwise stroked (`w` = stroke width, default 1.8). */
export type ModeIconPart =
  | { d: string; fill?: boolean; w?: number }
  | { c: [number, number, number]; fill?: boolean; w?: number }
  | { r: [number, number, number, number, number]; fill?: boolean; w?: number };

export const MODE_ICONS: Record<ModeIconName, ModeIconPart[]> = {
  /* ★★ b98 THE MESH LOG's glyphs (the gallery's MESH chip and each network's hourly item, vibe_mesh_gallery.h) — our own
   *  drawings in the house line style, never a network's logo (Stuart's rule). ONE source for the web and the app. */
  meshChat: [   // the MESH chip: a speech bubble holding three linked nodes — the public chat of a mesh
    { d: 'M4.5 4.5h15a2 2 0 0 1 2 2v8.5a2 2 0 0 1-2 2h-8l-4.5 3.5V17h-2.5a2 2 0 0 1-2-2V6.5a2 2 0 0 1 2-2Z' },
    { d: 'M8 12.5l4-4 4 4', w: 1.4 },
    { c: [8, 12.5, 1.5], fill: true }, { c: [12, 8.5, 1.5], fill: true }, { c: [16, 12.5, 1.5], fill: true },
  ],
  meshHex: [    // MeshCore: a hexagonal cell, its repeater at the middle reaching three corners
    { d: 'M12 2.8l8 4.6v9.2l-8 4.6-8-4.6V7.4Z' },
    { d: 'M12 12V2.8M12 12l8 4.6M12 12l-8 4.6', w: 1.3 },
    { c: [12, 12, 2], fill: true },
  ],
  meshTri: [    // Meshtastic: three handheld nodes in a ring, each linked to the other two, a wave from the top one
    { c: [12, 8, 2.2] }, { c: [5.5, 18, 2.2] }, { c: [18.5, 18, 2.2] },
    { d: 'M10.8 9.9 6.7 16.1M13.2 9.9l4.1 6.2M7.7 18h8.6', w: 1.4 },
    { d: 'M9 3.6a4.5 4.5 0 0 1 6 0', w: 1.4 },
  ],
  meshHam: [    // MeshCom: an amateur mast (the A-frame) with a speech bubble beside it
    { d: 'M5 21 7.5 9 10 21M6.1 16.5h2.8' },
    { d: 'M13 3.5h7a1.5 1.5 0 0 1 1.5 1.5v5a1.5 1.5 0 0 1-1.5 1.5h-3.8L13.5 14v-2.5h-.5A1.5 1.5 0 0 1 11.5 10V5A1.5 1.5 0 0 1 13 3.5Z', w: 1.5 },
    { d: 'M4.5 7.2a4 4 0 0 1 6 0', w: 1.4 },
  ],
  paraglider: [ // FANET: a paraglider's canopy, its lines down to the pilot
    { d: 'M2.8 9.5C5.5 4.6 18.5 4.6 21.2 9.5' },
    { d: 'M3.5 9.4 12 18.5M20.5 9.4 12 18.5M8.5 7.4 12 18.5M15.5 7.4 12 18.5', w: 1.1 },
    { c: [12, 19.6, 1.6], fill: true },
  ],
  /* ★★★ beta96 the SERVERS glyph — network nodes — ONE source: the app's ServersChip (SectionIcon 'instance' draws these
   *  parts) and the web map's SERVERS chip (Stuart 11-27: "servers glyph is not the one we use everywhere else") */
  servers: [
    { c: [6, 7, 2], w: 1.7 }, { c: [18, 7, 2], w: 1.7 }, { c: [12, 18, 2], w: 1.7 },
    { d: 'M8 7h8M7.2 8.7 10.8 16.3M16.8 8.7 13.2 16.3', w: 1.7 },
  ],
  /* ★★★ beta96 THE NAVTEX GLYPH (Stuart 11-27 picked "C": "mast and sheet probably fits best as the icons for the
   *  transmission stations are the same masts") — a coast-station mast (the station markers' own A-frame and crossbar,
   *  navtexMap.ts navIcon) sending, its message coming out as a printed sheet with a torn edge: navigational telex.
   *  Our own drawing. ONE source: the map's station markers, LAYERS, the LIST's NAVTEX tab — web and app. */
  navtex: [
    { d: 'M7 13 9.5 3l2.5 10M8 9.5h3' },
    { d: 'M5.2 3.6a4.5 4.5 0 0 0 0 5.3M13.8 3.6a4.5 4.5 0 0 1 0 5.3', w: 1.6 },
    { d: 'M11 13.5h9v6.6l-1.5-1-1.5 1-1.5-1-1.5 1-1.5-1-1.5 1Z' },
    { d: 'M13 16h5', w: 1.5 },
  ],
  /* ★★★ beta96 THE AUTO-ZOOM STATE (Stuart 11-27) on the map's MAP chip and its AUTO key: a magnifier with an "A" (auto zoom
   *  on); the magnifier PAUSED (‖ — a card is open, amber); the bare magnifier under a NO-ENTRY sign (off: you moved the
   *  map — the sign drawn in red by its holder). One source for the web and the app. */
  zoomAuto: [ { c: [10, 10, 6.5] }, { d: 'M14.8 14.8 20.5 20.5', w: 2.2 }, { d: 'M7.4 13 10 6.8l2.6 6.2M8.3 11h3.4', w: 1.6 } ],
  zoomPause: [ { c: [10, 10, 6.5] }, { d: 'M14.8 14.8 20.5 20.5', w: 2.2 }, { d: 'M8.4 7.4v5.2M11.6 7.4v5.2', w: 2 } ],
  zoomLens: [ { c: [10, 10, 6.5] }, { d: 'M14.8 14.8 20.5 20.5', w: 2.2 } ],
  noEntry: [ { c: [12, 12, 10.2], w: 2.2 }, { d: 'M4.8 19.2 19.2 4.8', w: 2.4 } ],
  // ★ the LIST's sort (Stuart 12:58): NEAREST — range rings round the receiver; LATEST is the house clock
  nearest: [ { c: [12, 12, 8.5], w: 1.6 }, { c: [12, 12, 4.5], w: 1.6 }, { c: [12, 12, 1.5], fill: true } ],
  /* ★ STATS (Stuart 11-27: "a bar graph with a line graph over it … more rounded"): four bars, uneven and rising, their
   *  tops rounded, and one smooth wave above them clear of every top. Our own drawing. 'statsLine' = the bars outlined. */
  stats: [
    { d: 'M3 21v-4.25a1.75 1.75 0 0 1 3.5 0V21z', fill: true },
    { d: 'M8 21v-9.25a1.75 1.75 0 0 1 3.5 0V21z', fill: true },
    { d: 'M13 21v-6.25a1.75 1.75 0 0 1 3.5 0V21z', fill: true },
    { d: 'M18 21v-11.25a1.75 1.75 0 0 1 3.5 0V21z', fill: true },
    { d: 'M2.5 11.5C5.5 9.2 7.2 6.2 10 6.6s4.2 2.4 6.6 0.6S19.5 2.8 21.6 2.6', w: 1.9 },
  ],
  statsLine: [
    { d: 'M3.8 21v-4.25a0.95 0.95 0 0 1 1.9 0V21', w: 1.6 },
    { d: 'M8.8 21v-9.25a0.95 0.95 0 0 1 1.9 0V21', w: 1.6 },
    { d: 'M13.8 21v-6.25a0.95 0.95 0 0 1 1.9 0V21', w: 1.6 },
    { d: 'M18.8 21v-11.25a0.95 0.95 0 0 1 1.9 0V21', w: 1.6 },
    { d: 'M2.5 11.5C5.5 9.2 7.2 6.2 10 6.6s4.2 2.4 6.6 0.6S19.5 2.8 21.6 2.6', w: 1.9 },
  ],
  /* ★ beta96 a list: three rows, each with its bullet — the web map's LIST chip (there was no house list glyph) */
  /* ★★ V12 the map drawer's LIVE WATERFALL (Stuart 11-27): a spectrum trace over the waterfall's falling lines */
  /* ★★ redrawn to Stuart's design (11-27 evening): the TRACE on top — a noise floor with three peaks of different heights;
   *  below it a SOLID block (the waterfall) cut by dark lines of different widths, each straight under its peak: the
   *  signals running down the waterfall. Single colour: the lines are the gaps between the block's filled columns. */
  waterfall: [
    { d: 'M3 10.5H6.5L8 3.5L9.5 10.5H12L13.5 6.5L15 10.5H17L18 8.5L19 10.5H21' },
    { d: 'M4.5 13H7v8H4.5A1.5 1.5 0 0 1 3 19.5v-5A1.5 1.5 0 0 1 4.5 13Z', fill: true },
    { r: [9, 13, 3.8, 8, 0], fill: true },
    { r: [14.2, 13, 3.3, 8, 0], fill: true },
    { d: 'M18.6 13H19.5A1.5 1.5 0 0 1 21 14.5v5A1.5 1.5 0 0 1 19.5 21H18.6Z', fill: true },
  ],
  list: [
    { d: 'M9 6h11M9 12h11M9 18h11' },
    { c: [4.5, 6, 1.2], fill: true }, { c: [4.5, 12, 1.2], fill: true }, { c: [4.5, 18, 1.2], fill: true },
  ],
  aircraft: [
    { d: 'M12 1.8c.95 0 1.45.85 1.45 1.9v5.1l8 4.8v2.4l-8-2.45v4.95l2.3 1.75v1.85L12 21.1l-3.75 1v-1.85l2.3-1.75V13.55l-8 2.45v-2.4l8-4.8V3.7c0-1.05.5-1.9 1.45-1.9Z', fill: true },
  ],
  ship: [
    { d: 'M2.5 13.5h19l-3 5.5h-13Z', fill: true },
    { d: 'M6.5 13.5V10h9v3.5' },
    { d: 'M9 10V6.5h4V10' },
    { d: 'M11 6.5V3' },
    { d: 'M2 22c1.7-1.1 3.3-1.1 5 0s3.3 1.1 5 0 3.3-1.1 5 0 3.3 1.1 5 0', w: 1.5 },
  ],
  beacon: [
    { d: 'M12 9.5 8 21.5M12 9.5l4 12M9.3 17.5h5.4M10.4 14h3.2' },
    { c: [12, 7.5, 1.6], fill: true },
    { d: 'M8.2 3.9a5.4 5.4 0 0 0 0 7.2M15.8 3.9a5.4 5.4 0 0 1 0 7.2' },
    { d: 'M5.3 1.6a9 9 0 0 0 0 11.8M18.7 1.6a9 9 0 0 1 0 11.8', w: 1.5 },
  ],
  sensor: [
    { d: 'M9.8 14.6V4.4a2.2 2.2 0 0 1 4.4 0v10.2a4 4 0 1 1-4.4 0Z' },
    { c: [12, 18, 1.9], fill: true },
    { d: 'M12 16V8.5', w: 2 },
    { d: 'M16.8 6h2.5M16.8 9.5h2.5M16.8 13h2.5', w: 1.5 },
  ],
  aprs: [
    { d: 'M12 22s-6.5-5.8-6.5-11a6.5 6.5 0 0 1 13 0c0 5.2-6.5 11-6.5 11Z' },
    { c: [12, 11, 2.3], fill: true },
  ],
  tv: [
    { r: [2.5, 7.5, 19, 13, 2] },
    { d: 'M8 2.5l4 5 4-5' },
    { r: [5.5, 10.5, 10, 7, 1], w: 1.4 },
    { c: [18.5, 12, 0.9], fill: true },
    { c: [18.5, 15.5, 0.9], fill: true },
  ],
  fax: [
    { r: [2, 7.5, 4.6, 14, 2.3] },
    { r: [8.5, 11, 13.5, 10.5, 1.5] },
    { d: 'M10.8 11V3h7.5l1.7 1.7V11' },
    { d: 'M12.8 6h4.6M12.8 8.5h4.6', w: 1.4 },
    { d: 'M11.5 14.5h.01M14 14.5h.01M16.5 14.5h.01M11.5 17.5h.01M14 17.5h.01M16.5 17.5h.01', w: 2.2 },
  ],
  teleprinter: [
    { r: [2.5, 8.5, 19, 9, 1.8] },
    { d: 'M7 8.5V2.5h10v6' },
    { d: 'M7 14v7.5h10V14' },
    { d: 'M9.2 17.2h5.6M9.2 19.6h3.6', w: 1.4 },
    { c: [18.3, 11.5, 0.9], fill: true },
  ],
  morseKey: [
    { r: [2.5, 18, 19, 3.5, 1] },
    { d: 'M4.5 14.6 17.5 11.4' },
    { d: 'M7.5 13.9V18M15 12V18', w: 1.6 },
    { r: [14.6, 7.3, 6.4, 2.6, 1.3], fill: true },
    { d: 'M17.8 9.9v1.6' },
  ],
  keyboard: [
    { r: [2, 6.5, 20, 12, 2] },
    { d: 'M6 10.2h.01M9.3 10.2h.01M12.6 10.2h.01M15.9 10.2h.01M18 10.2h.01M7.6 13h.01M10.9 13h.01M14.2 13h.01M17.4 13h.01', w: 2.1 },
    { d: 'M8 15.9h8' },
  ],
  spots: [   // a globe with stations spotted on it — weak-signal modes heard worldwide
    { c: [12, 12, 9], w: 1.6 },
    { d: 'M12 3c-2.6 2.6-3.6 5.6-3.6 9s1 6.4 3.6 9c2.6-2.6 3.6-5.6 3.6-9S14.6 5.6 12 3ZM3.3 9.5h17.4M3.3 14.5h17.4', w: 1.2 },
    { c: [7, 7.5, 1.9], fill: true },
    { c: [16.8, 11.8, 1.9], fill: true },
    { c: [10, 17.5, 1.9], fill: true },
  ],
  broadcast: [
    { c: [6, 18, 2], fill: true },
    { d: 'M6 12.5a5.5 5.5 0 0 1 5.5 5.5' },
    { d: 'M6 7a11 11 0 0 1 11 11' },
    { d: 'M6 2a16 16 0 0 1 16 16', w: 1.5 },
  ],
  /* ★★★ 12-12 THE ONE RADIO (Stuart: "anywhere we use a radio glyph it needs to be replaced with the one from the app") — the
   *  app's own radio, the tune keys' etched glyph (components/DrumWheel.tsx buildIconPath, 14 units), scaled ×24/14: the whip
   *  leaning in to the box's top-right corner, the box, the dial. Copied stroke for stroke into the pages that cannot import
   *  this table — directory/public/index.html radioGlyph, community-map.html RADIO_PATHS, handheld-ui map_page.h mapHouse —
   *  and test_decoder_bands holds them to it. The web deck's #mTuneGlyph is the 14-unit original. */
  radio: [   // the AMATEUR group's heading, the maps' TUNE chip
    { d: 'M15.4 1.7 19.7 7.7' },
    { r: [2.6, 7.7, 18.8, 13.7, 2.1] },
    { c: [7.7, 15.4, 3.4] },
  ],
  balloon: [   // ★ V12 a weather balloon, its line and the sonde hanging below
    { d: 'M12 2.2c3.6 0 6.2 2.7 6.2 6.1 0 3.6-3.2 6.6-6.2 7.6-3-1-6.2-4-6.2-7.6 0-3.4 2.6-6.1 6.2-6.1Z' },
    { d: 'M12 15.9v3.2', w: 1.4 },
    { r: [9.6, 19.1, 4.8, 3.2, 0.6], fill: true },
  ],
  pager: [   // a pager: the case, its screen, one key
    { r: [3, 6, 18, 12, 2.5] },
    { r: [6, 9, 9, 4, 1], w: 1.5 },
    { c: [17.5, 15, 1.3], fill: true },
  ],
  clock: [
    { c: [12, 12, 9] },
    { d: 'M12 6.8V12l3.6 2.2' },
  ],
  map: [   // a folded paper map, three panels — the house line style, not the colour emoji it replaced
    { d: 'M2.5 6.2 8.8 3.5l6.4 2.7 6.3-2.7v14.3l-6.3 2.7-6.4-2.7-6.3 2.7Z' },
    { d: 'M8.8 3.5v14.3M15.2 6.2v14.3', w: 1.5 },
  ],
  satellite: [   // ★ V12 SATELLITE mode: a body tipped 45° with a solar panel either side, its downlink waves below-left
    { d: 'M10.6 8.2l3.6-3.6 3.6 3.6-3.6 3.6z' },
    { d: 'M12.4 6.4 9.6 3.6 6.8 6.4l2.8 2.8M16 10l2.8 2.8-2.8 2.8-2.8-2.8', w: 1.5 },
    { d: 'M6.6 14.2a3.6 3.6 0 0 0 3.2 3.2M3.6 14a6.6 6.6 0 0 0 6.4 6.4', w: 1.5 },
    { c: [11.2, 12.8, 1.2], fill: true },
  ],
  picture: [   // a framed picture: the sun over hills
    { r: [2.5, 4, 19, 16, 2] },
    { c: [8.3, 9.3, 1.7], fill: true },
    { d: 'M3 17.5l5.2-5 4 3.8 2.8-2.7 5.5 5.2' },
  ],
  logbook: [   // ★ b101 a bound logbook: the cover, its spine, ruled lines
    { r: [4.5, 2.5, 15, 19, 1.8] },
    { d: 'M8.5 2.5v19', w: 1.5 },
    { d: 'M11.5 7.5h5M11.5 11h5M11.5 14.5h3.5', w: 1.5 },
  ],
  mic: [   // ★ b101 digital voice: a microphone on its stand
    { r: [9, 2.5, 6, 11.5, 3] },
    { d: 'M5.5 11a6.5 6.5 0 0 0 13 0', w: 1.6 },
    { d: 'M12 17.5v3.5M8.5 21h7', w: 1.6 },
  ],
  more: [   // ★ b101 MORE…: three dots
    { c: [5, 12, 1.9], fill: true },
    { c: [12, 12, 1.9], fill: true },
    { c: [19, 12, 1.9], fill: true },
  ],
};

/**
 * The glyph for a mode / decoder id, or null for one with none (a demodulator, SCANNER, GALLERY…).
 * ★ Ids are every client's: ours (adsb, ism, ndb, ais, dsc, aprs, cw, psk, jtty, rtty, navtex, wefax, sstv, time, ft8,
 *   dab) and OpenWebRX's (hfdl, vdl2, packet, fax, bpsk31, rtty170, cwdecoder, wspr…), so the app's OWRX list gets them too.
 * ★ NOT for the DEMODULATOR 'cw' (the mode grid's CW key is a way to listen, not a decoder) — callers ask only from
 *   decoder / whole-radio keys.
 */
export function modeIconFor(id: string): ModeIconName | null {
  const k = id.toLowerCase().replace(/[^a-z0-9]/g, '');
  switch (k) {
    case 'ale': return 'radio';   // ★ V12 2G HF ALE: a net's link-setting bursts
    case 'adsb': case 'hfdl': case 'selcal': case 'acars': case 'vdl2': case 'vdl': case 'hfdlmap': case 'avdata': case 'airsea': return 'aircraft';   // ★★★ beta96 AIR & SEA LIVE wears ADS-B's aircraft (ModeSelector's iconId="adsb")
    case 'ais': case 'dsc': case 'navtex': case 'sitora': case 'sitor': case 'amtor': return 'ship';   // ★ SITOR-A beside NAVTEX (SITOR-B)
    case 'ndb': case 'ncdxf': case 'vor': case 'ils': case 'vormap': return 'beacon';   // ★ V12 NCDXF / IARU beacons · VOR / ILS (a ground navaid, as an NDB)
    case 'sarsat': case 'epirb': case 'elt': case 'plb': return 'ship';  // ★ V12 406 MHz beacons (EPIRBs, mostly)
    case 'ism': return 'sensor';
    // ★★ b98 the gallery's hourly mesh logs: the MESH chip, and each network's own glyph ("meshlog-<net>")
    case 'meshlog': return 'meshChat';
    case 'meshlogmeshcore': return 'meshHex';
    case 'meshlogmeshtastic': return 'meshTri';
    case 'meshlogmeshcom': return 'meshHam';
    case 'meshlogfanet': return 'paraglider';
    case 'meshlogloraaprs': return 'aprs';
    case 'sondes': case 'sonde': case 'rs41': case 'radiosonde': return 'balloon';   // ★ V12 radiosondes
    case 'balloon': return 'balloon';   // ★ V12 amateur balloons (UKHAS / Horus / SSDV) — the same glyph
    case 'paging': case 'pocsag': case 'flex': case 'pager': return 'pager';   // ★ V12 PAGING (and OpenWebRX's POCSAG)
    case 'aprs': case 'packet': return 'aprs';
    case 'sstv': return 'tv';
    case 'wefax': case 'fax': return 'fax';
    case 'rtty': case 'rtty45': case 'rtty50': case 'rtty85': case 'rtty170': case 'rtty450': case 'mfrtty': return 'teleprinter';
    case 'cw': case 'morse': case 'cwdecoder': case 'cwskimmer': return 'morseKey';
    case 'psk': case 'bpsk31': case 'bpsk63': case 'psk31': case 'psk63': case 'jtty': case 'mfsk': case 'hell': return 'keyboard';
    case 'tones': case 'dtmf': case 'zvei': case 'ccir': return 'keyboard';   // ★ V12 DTMF + 5-tone: a keypad's tones
    case 'lrpt': case 'meteor': return 'picture';   // ★ V12 METEOR LRPT: a weather-satellite picture (the gallery's METEOR kind)
    case 'sat': case 'satellite': case 'orbcomm': case 'skyplot': return 'satellite';   // ★★ 2026-11-24 ORBCOMM + the sky plot (the gallery's kind)   // ★ V12 SATELLITE mode (one key for every satellite)
    case 'ft8': case 'ft4': case 'wspr': case 'js8': case 'jt65': case 'jt9': case 'q65': case 'fst4': case 'fst4w':
    case 'msk144': case 'digi': case 'spots': case 'spotsband': return 'spots';
    case 'dab': case 'rds': case 'advrds': case 'same': case 'eas': case 'drm': return 'broadcast';   // ★ b101 DRM beside DAB
    case 'freedv': case 'm17': case 'dvsig': case 'dvid': return 'mic';   // ★ b101 digital voice
    case 'dxlog': return 'logbook';   // ★ b101
    case 'more': return 'more';       // ★ b101 the MORE… door
    case 'amateur': return 'radio';
    case 'time': return 'clock';
    case 'map': case 'spotsmap': case 'owrxmap': return 'map';
    case 'files': case 'owrxfiles': return 'picture';
    default: return null;
  }
}

/** The glyph as an inline <svg> string (the web client) — stroked/filled in currentColor, so it follows the button. */
export function modeIconSvg(name: ModeIconName, cls = 'modeIco'): string {
  const parts = MODE_ICONS[name].map(p => {
    const paint = p.fill ? 'fill="currentColor" stroke="none"' : `fill="none" stroke="currentColor" stroke-width="${p.w ?? 1.8}"`;
    if ('d' in p) return `<path d="${p.d}" ${paint}/>`;
    if ('c' in p) return `<circle cx="${p.c[0]}" cy="${p.c[1]}" r="${p.c[2]}" ${paint}/>`;
    return `<rect x="${p.r[0]}" y="${p.r[1]}" width="${p.r[2]}" height="${p.r[3]}" rx="${p.r[4]}" ${paint}/>`;
  }).join('');
  return `<svg class="${cls}" viewBox="0 0 24 24" aria-hidden="true" focusable="false" stroke-linecap="round" stroke-linejoin="round">${parts}</svg>`;
}
