/**
 * tutorial.ts — the web client's first-run tour.
 *
 * ★★★ THE REAL CONTROLS LIGHT UP; THE WORDS SIT IN A PANEL. Captions pinned over the buttons
 *     themselves were the obvious design and the wrong one: the control card rearranges with the
 *     window (wide, the tune and zoom pads flank the frequency; narrow, they flow under it — see
 *     #mcard in index.html), so an anchored bubble has no stable place to be and would have to be
 *     re-measured on every reflow. Making the CONTROL breathe and putting the text in one fixed
 *     panel means the layout can do whatever it likes and the tour still points at the right
 *     thing (Stuart's call: "a box on screen a bit like the decoder box ... easier than trying to
 *     put captions over the controls themselves due to varying screen sizes and layouts").
 *
 * ★★★ IT NEVER RUNS ITSELF. It is reached only from "View tutorial" on the start screen, and that
 *     button is there on every visit — having seen it once must not take it away, because the one
 *     person who wants it again is the one who half-read it the first time. localStorage records
 *     that it has been seen; nothing in here consults that record to decide whether to run.
 *
 * ★★ A STEP WITH NOTHING TO POINT AT IS SKIPPED, NOT SHOWN. #mChat is deliberately GREYED rather
 *    than hidden on a receiver with no shared dial (index.html keeps the stack symmetrical), so
 *    "this is CHAT" on such a server would be a tour of a dead button. Same rule as AGENTS.md's
 *    "a control that only works on one radio should not be there": do not describe what is not
 *    usable here.
 */
import { pushBack } from './gamepad';

import { SEEN_KEY, tutorialSeen } from './tutorialSeen';   // ★★ b100 page diet: its own file (the gate reads it without the tour)
export { tutorialSeen };

function markSeen() {
  try { localStorage.setItem(SEEN_KEY, '1'); } catch { /* private mode; the tour still ran */ }
}

type Step = {
  /** Element ids of every control this step lights up. The FIRST one that exists decides
   *  whether the step is shown at all; the rest are lit if they are there. */
  ids: string[];
  /** Names the control, so the panel and the glow cannot be read as belonging to different
   *  things — the tour is text in one corner and motion in another, and only the title joins
   *  them up. ★ Or a function of the page (the controller-in-use card). */
  title: string | (() => string);
  /** ★ Text, or a function of the receiver — an Icom's zoom is the radio's span ladder, so the card says so. */
  body: string | (() => string);
};
/** ★ The radio menu has the SDRplay AGC row (renderRspVagc drew it: an RSP whose server reports the choice). */
const onVagcRow = (): boolean => { const r = document.getElementById('rowRspVagc'); return !!r && !r.hidden; };
/** ★ SAVE FOR ALL is offered (main.ts shows its row only on a *.vibeserver.vibesdr.net address). ★★ b100 the ALL SERVERS
 *  block itself is on every server now (EXPORT / IMPORT SETTINGS), so the test is the SAVE row. */
const saveAllShown = () => document.getElementById('dispAllRow')?.hidden === false;
/** ★ SERVER (the owner's password box / SERVER ADMIN) is offered — main.ts refreshAdminRow shows #srvBlock on a receiver
 *  with an admin password. */
const serverShown = () => document.getElementById('srvBlock')?.hidden === false;
/** ★ The server is serving an Icom transceiver (main.ts sets body.icom from hwinfo.radio.driver). */
const onIcom = () => document.body.classList.contains('icom');
/** ★★ V12 VFO A/B is offered here (main.ts abPaint shows the audio panel's STEREO row only where hwinfo says watch). */
const abOffered = () => document.getElementById('abStereoRow')?.hidden === false;
/** ★★ b101 Binaural AM / I/Q is offered in some mode on this server (main.ts syncBinauralRows marks each row). */
const binOffered = (id: string) => document.getElementById(id)?.dataset.offered === '1';
/** The binaural sentence, naming only what this server offers. */
function binauralCopy(): string {
  const am = binOffered('binAmRow'), iq = binOffered('binIqRow');
  const tune = document.getElementById('binTuneRow')?.hidden === false;
  // ★★ b101 Binaural Tuning (main.ts binTuneFrame): VFO A/B's mix wins while B is on screen, SSB from the waterfall cue
  const tuneS = tune ? ' BINAURAL TUNING leans the audio toward the ear on the side the signal is when you are off tune \u2014 '
    + 'above the dial, the right ear: tune up \u2014 and brings it back to the centre as you tune onto it.' : '';
  if (!am && !iq) return tuneS;
  const amS = 'BINAURAL AM puts the lower sideband in your left ear and the upper in your right, both locked to the carrier, '
    + 'so interference on one side stays in one ear and the programme sits in the middle';
  const iqS = 'BINAURAL I/Q, in CW, plays the audio as its two quadrature channels, 90\u00b0 apart, so CW signals of different pitch sit '
    + 'in different places';
  // ★★★ b101 LAYERS (binauralModes.ts): they combine, none switches another off
  const combine = (tune ? ` With BINAURAL TUNING on as well, it places the signal while you tune and hands over to ${am && iq ? 'them' : 'it'} once you are on the signal.` : '')
    + (abOffered() ? ' A second VFO on screen takes over (VFO A/B STEREO) until it goes.' : '');
  return ` For headphones, in the modes that offer ${am && iq ? 'them' : 'it'}: ${[am ? amS : '', iq ? iqS : ''].filter(Boolean).join('; ')}.`
    + tuneS + combine;
}
/** ★★★ V12: a pad, keyboard or remote is driving and the tune / zoom keys are tucked away (main.ts padTuckSync, index.html
 *  body.padTuck) — the card must not send anyone hunting for ‹ › and − + that are not there (AGENTS.md). */
const padTuck = () => document.body.classList.contains('padTuck');

// ★ Ids are the card's (#mcard) — the only control surface. (A retired desktop bar once carried
//   look-alike ids; pointing at one lit up a bar nobody could see. It has since been deleted.)
const STEPS: Step[] = [
  {
    ids: ['mVfoDown', 'mVfoUp', 'mStep', 'mZoomOut', 'mZoomIn'],
    title: () => (padTuck() ? 'Tuning and zoom — your controller and the step button' : 'Tuning and zoom — ‹ ›, the step button, − and +'),
    // ★★ ON AN ICOM ZOOM IS THE RADIO'S OWN SCOPE SPAN (±2.5 kHz to ±500 kHz on an IC-7300) — one press, one rung.
    //    There is nothing finer to zoom into: the scope has 475 points. Say so, or a listener hunts for more.
    body: () => (padTuck()
          ? 'These are your main controls. While a game controller, a keyboard or a remote is driving, the ‹ › tune keys '
            + 'and the − + zoom keys are tucked away to make room — touch the screen or use a mouse and they come back '
            + '(MENU, then CONTROLS: TUCK AWAY TUNE AND ZOOM KEYS under GAME CONTROLLER turns this off). A controller tunes and zooms itself — '
            + 'the face buttons, or the two sticks turned; CONTROLLER GUIDE in MENU says which, and SELECT turns FINE on and off. '
            + 'A MIDI controller can have a FINE button too (CONTROLLERS…, MAP A CONTROL, FINE tuning: on / off, or while held) — the wheel then tunes fine. A keyboard tunes with < and > (hold Shift for fine steps) '
            + 'and zooms with − and +. Each tune '
            + 'moves the dial by the amount shown on the step button [[@mStep]] — press it to change the step. '
            + 'For a finer touch without changing it, tap FINE between the tune keys: they then step a tenth of the step '
            + '(50 Hz on 500 Hz) until a few seconds pass with no tuning. Whenever fine tuning is on (FINE, Shift, SELECT, a MIDI FINE button) '
            + 'the step button flashes FINE and the fine step. '
            + (onIcom() ? 'Zoom steps the Icom\u2019s own scope span, one setting at a time.' : '')
            + ' In DAB, ISM and BAND SKIM, tuning steps one multiplex or band instead.'
            + (abOffered()
              ? ' The step button\u2019s menu also turns on VFO A/B: a second VFO on the same radio, heard at the same '
                + 'time — the lower frequency in your left ear, the higher in your right. A tap of START (or \u25B3 with '
                + 'two sticks, or V on a keyboard) switches which VFO you tune. Not on FM broadcast.'
              : '')
          : 'These are your main controls. Use [[‹]] and [[›]] to move the dial by the amount shown '
        + 'on the step button [[@mStep]] — press it to change the step. '
        + (onIcom()
          ? 'Use [[−]] and [[+]] to step the Icom\u2019s own scope span, one setting at a time — the waterfall is the '
            + 'radio\u2019s scope, so it cannot zoom finer than the radio shows.'
          : 'Use [[−]] and [[+]] to zoom the spectrum and waterfall.')
        // ★★ V12 hop keys (2026-11-03): in DAB, ISM and DIGI BAND the arrows step blocks / bands — say what the labels mean.
        + ' In DAB, ISM and BAND SKIM, [[‹]] and [[›]] step one multiplex or band instead: each names the one it goes to, '
        + 'and the one you are on is shown above the radio sign between them.'
        // ★★ V12 VFO A/B — WHERE IT IS (AGENTS.md copy rule): switched on in the step button's menu, switched between with
        //    the A/B key that then sits between ‹ and ›, the ears by frequency.
        + (abOffered()
          ? ' The step button\u2019s menu also turns on VFO A/B: a second VFO on the same radio, heard at the same '
            + 'time — the lower frequency in your left ear, the higher in your right. While it is on, the A/B key between '
            + '[[‹]] and [[›]] picks which VFO these controls tune (or tap the other needle; V on a keyboard). A decoder '
            + 'or the spots run on the VFO selected when you start them, so you can decode on one and listen on the other; '
            + 'the decoding VFO says DEC on its needle. Not on FM broadcast.'
          : '')),
  },
  {
    // ★ The demodulator "button" is the MODE readout inside the pill — mobile.ts binds
    //   $('mMode').onclick to openModePicker(), and the decoders were folded into that same
    //   picker when the DECODERS button became CHAT. It is the control, so it is the target.
    ids: ['mMode'],
    title: 'The demodulator button',
    body: 'The demodulator button [[@mMode]] opens the audio modes and the decoders — how you listen, '
        + 'plus things like RTTY and weather fax. Where this server has them, synchronous AM sits beside AM: SAM (locked to '
        + 'the carrier, so selective fading does not distort), SAM-U and SAM-L (one sideband), ECSS-U and ECSS-L (the same '
        + 'lock with an SSB-style filter), AM-ST (AM Stereo, C-QUAM compatible) and DSB (locks to the sidebands themselves, for '
        + 'when the carrier fades out or is missing). Where the server offers it for the mode you '
        + 'are in, AUTO sits above SYNC between the bandwidth sliders: the receiver sets the width itself (SSB to the voice '
        + 'being sent \u2014 stopping at your top edge in the amateur bands, opening up elsewhere \u2014 CW round '
        + 'the keyed tone, AM away from a neighbour, FM narrower for a weak station) and the sliders show what it chose. Move a '
        + 'slider and AUTO switches off \u2014 except the upper edge in SSB, which raises AUTO\u2019s limit and leaves it on. '
        + 'Where this server has them, two digital voice modes join them, each silent until it decodes and '
        + 'with the station line saying what it hears: FreeDV after LSB (HF; a FREEDV row in this menu, in place of the '
        + 'bandwidth, starts on AUTO \u2014 pick RADE V2 (what FreeDV 3 sends), RADE V1, 700D, 700E or 1600 there when AUTO '
        + 'cannot settle; a RADE station\u2019s callsign is checked before it is shown, so the line shows it as \u201clast\u201d '
        + 'once it has come through; FREEDV SIDEBAND under it '
        + 'starts on AUTO, USB on every band as FreeDV 3 uses (a FreeDV 2 station still on LSB is found too), with USB and LSB by hand for a station '
        + 'that is not), and, where the server has the Codec 2 library, M17 after NFM (2 m and '
        + '70 cm, where the radio reaches them; the line names who is talking, then their text, position or SMS, and there is '
        + 'no bandwidth to set). DV ID, after them, says who is talking on a DMR, D-STAR, System Fusion, NXDN or dPMR channel '
        + '\u2014 never the voice: its box picks AUTO or one system, and lists each transmission (callsigns, radio IDs, talkgroup, '
        + 'talker alias and, on the amateur bands, a position for the MAP). Analogue FM on the same channel still plays. '
        + 'In MORE… there (the decoders, then the maps and the gallery under VIEWS), the modes that tune the radio themselves and open '
        + 'their own view (AIR & SEA LIVE, DAB, ISM, SATELLITE, BAND SKIM) come first, under TUNES THE RADIO ITSELF — they '
        // ★★ V12 DAB own station (docs/v12/DAB-OWN-STATION.md) — where the server allows it, a pick is the listener's alone
        + 'are in this menu too; DAB\u2019s station list marks \u25B6 2 beside a station two listeners are hearing, and where the '
        + 'server gives each listener their own station a pick changes only what you hear (the multiplex stays shared); they '
        // ★★★ beta96 THE AIR & SEA MAP (docs/v12/ONE-MAP.md) + MENU CONSOLIDATION (Stuart 11-26): ONE AIR & SEA LIVE key for
        //     ADS-B, the DATALINK, AIS, MARITIME, NDB, VOR MAP and SONDES; ★★★ V12 the map CARDS (MAP-CONTROL-CARDS.md, 11-27): no top
        //     bar — TUNE / LAYERS chips, the ✕ corner, the pill, CHAT, the LIST drawer (words re-checked against tracks.ts); VIEWS' AIR & SEA
        + 'are in this menu too; AIR & SEA LIVE takes the radio to aircraft or ships (the last one you used here, else ADS-B) and opens the AIR & SEA map — one map for every aircraft, ship, NAVTEX station, sonde and navaid this server holds. '
        + 'The map takes the whole window; small chips on its edges open cards. TUNE moves the radio (ADS-B, the datalink’s ACARS and VDL2 bands — ACARS + VDL2 together on a wide enough capture — VOR MAP, NDB, AIS, MARITIME, the sonde bands; the live one lit), and LAYERS is your own view (a row for each source with how many it has — ADS-B, VDL2, ACARS, HFDL, ADS-C, SHIPS, DSC, NAVTEX, NDB, VOR, SONDES, SEA AREAS — switched on and off for you alone; nothing is sent to the radio). NDB is live in NDB mode; the rest of the time it shows every beacon this server has heard (background decoding included), in the map\u2019s time window, faded by age, in the LIST under NAVAIDS. '
        // ★★★ beta96 the maps' scope (mapScope.ts) and AIR & SEA LIVE pressed while lit (Stuart 11-26)
        + 'On a server with more than one radio (or a feed), OTHER RADIOS ON THIS SERVER in the LAYERS card hides what the other radios heard — off, the map shows only this radio’s own decodes and the counts follow; THIS SESSION beside the time window in MAP CONTROLS shows only what was first heard since you opened the mode (it starts again each visit). Both are your own view, never on the AIR & SEA viewer. AIR & SEA LIVE pressed again brings the map back; the red ✕ in the map’s top-left corner leaves the mode. '
        + 'On a shared tuner the pill at the top of the map says so (“Shared VFO: Ask before changing mode or exiting 2/5”) — tap it, or the CHAT chip on the right edge, to ask; where the owner asks newcomers to ask first, TUNE and the ✕ are greyed until you have asked — panning, zooming, the chips, tabs and cards are always yours. '
        + 'Every aircraft is drawn as on the ADS-B map, whichever source heard it (its type’s silhouette, its operator’s badge, the flag), each one gliding to its new position; range rings, AUTO and FIT are in MAP CONTROLS (FIT frames everything once; where HFDL or DSC positions are on the map AUTO follows the latest HFDL / DSC \u2014 the map flies to each new one, an HFDL aircraft with the ground station it was heard via, a DSC ship on its own, and its pill at the foot names it; AUTO off leaves the camera where it is); the LIST drawer in the bottom-left corner has tabs — AIRCRAFT, MESSAGES (tap an aircraft for its own), SHIPS, NAVTEX, NAVAIDS, SONDES — and, on a live map, a tab at its top-left that swaps it for a small live waterfall. With ADS-B live its GAIN is in the TUNE card, and NEWEST, FURTHEST and LONGEST TRACKED are in STATS. VIEWS, at the foot of this menu, '
        // ★★★ V12 beta90 (Stuart, 2026-11-21): VIEWS' map keys — each only where this server has something for it
        + 'holds AMATEUR (every station the digital modes, CW, RTTY and PSK, APRS, the mesh nodes and the NCDXF beacons heard, background decoding and every listener, '
        + 'over the last hour, day, week, month or all of it — every layer the same window, the list in tabs SPOTS, MESSAGES (with LIVE for the CW and RTTY skimmers), APRS, MESH, BEACONS; a station’s card has its own messages; MESH remembers every ISM band) and AIR & SEA beside GALLERY (the same AIR & SEA map as a viewer: what this server holds, with no TUNE keys — nothing there moves the radio) — each only where this server has something for it. GALLERY’s small ADMIN key beside CLOSE (only on a server with an admin password) asks for that password and turns on MANAGING: DELETE on an open item, SELECT to tick several, DELETE ALL SHOWN for everything the filters show (it counts them first) — the same from the landing page with the radio off (ADMIN there, then SIGN IN ONLY on a one-radio server, then GALLERY CLEAN-UP); nobody listening is affected.  (on AIR & SEA LIVE’s TUNE keys) finds weather balloons (RS41, DFM, M10, M20) on 400–406 MHz '
        // ★★★ 11-30 the viewer maps open in their own tab (viewTab.ts — Stuart: "not over the radio"); AIR & SEA LIVE stays here
        + 'AMATEUR and AIR & SEA open in a NEW TAB of their own, so the radio keeps playing smoothly here however busy the map is (opening one again while its tab is open tells that tab instead — switch to it); only AIR & SEA LIVE, which tunes the radio, and the ISM decoder’s MAP of the mesh nodes open over the waterfall. SONDES (on AIR & SEA LIVE’s TUNE keys) finds weather balloons (RS41, DFM, M10, M20) on 400–406 MHz '
        + '(serial, height, climb; pick one for its track). '
        // ★★★ V12 SATELLITE (docs/v12/SATELLITE-MODE.md) — replaced SAT and the METEOR LRPT decoder key, 2026-11-20
        + 'SATELLITE lists every satellite\u2019s passes (up now first, each rated EXCELLENT to POOR by how high it climbs, greyed where this receiver cannot hear it); tap one and the '
        + 'radio tunes there, follows its Doppler (AUTO DOPPLER) and decodes it \u2014 METEOR pictures grow in its box (the key over the picture picks its channel: AUTO, the colour composite, or one channel \u2014 AUTO shows channel 4, infrared, on a night pass, when the daylight channels are dark), packets '
        + 'are listed (MAP shows where they are), a voice satellite shows a little globe with it overhead and its orbit dotted, '
        // ★★★ beta92 OPEN IN VFO B (docs/v12/SAT-VFOB.md)
        + 'another downlink of the same satellite inside the window (RS-44\u2019s CW beacon beside its transponder) gets OPEN IN VFO B in the box \u2014 VFO B there, decoded and Doppler-corrected, a line of its own, tap a line to choose which decoder the box shows \u2014 and on a pass '
        // ★★★ beta96 SCHEDULE / REMIND (docs/v12/SAT-SCHEDULE.md, Stuart 11-26)
        + 'to come SCHEDULE (where tuning moves nobody else: a radio of your own, a locked range, or you alone on it) tunes there at AOS and goes back to what you were on after LOS, PRIORITISE choosing which of two overlapping passes wins, while on a shared dial REMIND pops up shortly before it rises with LISTEN. '
        // ★★★ beta96 SINGLE MODE: SATELLITES (docs/v12/SAT-SINGLE.md) — the watch view; the box's note replaces EXIT
        + 'On a receiver its owner has set to SATELLITES only, you land in SATELLITE and watch the radio\u2019s own passes \u2014 the one on now or the next, its timetable, the last pass and GALLERY; during a linear transponder pass you get your own VFO across it with your own AUTO DOPPLER. The rest sit in HF and VHF tabs, opening on the band you are tuned to, grouped by use '
        + '— Aviation (HFDL: tune an HFDL frequency in USB first — it decodes your own dial — with MAP in its box for the AVIATION & MARITIME map, SELCAL, and on the VHF '
        + 'and UHF tabs VOR / ILS: tune a VOR in AM for the radial you are on FROM it, its ident and the station, with a compass card in the box '
        + '(two VORs\u2019 radials cross where you are), or an ILS localiser or glideslope for how far off the approach you are), Maritime (on the UHF tab '
        + '406 BEACONS: COSPAS-SARSAT distress beacons, mostly tests \u2014 everyone sees that one was heard, its kind and country; its identity and '
        + 'position go to the server\u2019s owner only, and real alerts are handled by the rescue authorities, not by VibeSDR), Amateur, '
        + 'Utility or Broadcast — each with an icon — and a UHF tab where a decoder there is offered: its Amateur group holds BALLOONS, '
        + 'high-altitude balloon payloads on 70 cm (tune one in USB: its UKHAS RTTY telemetry, Horus Binary packets and SSDV pictures are '
        + 'found by themselves, the pictures building up in the box as their packets arrive; RTTY SPEED, BITS, POLARITY, SHIFT and '
        + 'HORUS SPACING under the key pin what you know when AUTO cannot settle), and on the VHF and UHF tabs DTMF / 5-TONE, keypad tones and 5-tone '
        + 'selective calls on NFM or AM (DECODE and '
        + 'the 5-tone STANDARD under the key); its HF Amateur group holds MFSK (MFSK, OLIVIA, CONTESTIA, THOR, DOMINOEX and MT63 '
        + 'under one key, AUTO finding which, FAMILY and MODE under it when AUTO cannot) and its HF Utility group ALE, the soundings, '
        + 'calls and replies of HF nets that set up links, one line each \u2014 who called whom, and when (tune an ALE channel in USB; '
        + 'messages on the amateur bands); its HF Amateur group also holds BEACONS, the NCDXF '
        + 'beacons on 20 to 10 m, with BAND keys and FOLLOW under them, which keeps your own dial on one beacon as it moves up the '
        + 'bands (only where the dial is yours alone, never a shared one; tune by hand to stop it). With the VFO FREE, a small red DC Spike label marks the radio\u2019s DC '
        + 'spike, and WHAT IS THE DC SPIKE? under the Signal ID Wiki link in this menu explains it. Beside that link, EXPORT FOR '
        + 'ANALYSIS records 1 minute of unprocessed audio of the signal you are on (from before noise reduction and the notches) with a picture '
        + 'of the view and your settings, in a .zip to share with a club, a forum, another app or an AI assistant. Under the link, QRZ.COM '
        + 'opens the callsign lookup site and CW TERMS GUIDE explains the codes heard in Morse and RTTY (QTH, 73, RST, QTC, RYRY '
        + 'and the rest); in the CW, PSK, RTTY skimmer, JTTY and digital spots lists a callsign opens its QRZ.com page, and in '
        + 'the CW, RTTY and PSK boxes EXPLAIN shows the codes in plain English (RAW goes back). In the digital spots and band '
        + 'skimmer box EXPLAIN does the same for every message (FT8, FT4, FT2, JS8, WSPR, FST4W, CW, RTTY, PSK): who is '
        + 'calling whom, the signal reports, 73s and contest exchanges in words, with the message as sent kept under it.',
  },
  {
    ids: ['mMenu'],
    title: 'MENU',
    // ★ 2026-10-30: SIGNAL LABELS (src/utils/knownSignals.ts) is in the display settings' SPECTRUM section.
    // ★★★ b101 12-05: the frequency card's search lists them, with type / band / ON AIR NOW chips (signalSearch.ts), and a
    //    bookmark on a known signal is ONE label. The whole card re-read: MENU folds, DISPLAY → SPECTRUM → SIGNAL LABELS — unchanged.
    // ★★ 2026-11-12: the menu FOLDS (menuCats.ts) — VFO CENTRE / CENTRE / FIT on top, then SDR HARDWARE · DISPLAY ·
    //    CONTROLS · ABOUT, SAVE FOR ALL just above ABOUT. Every place below names its category (AGENTS.md copy rule).
    // ★★ 2026-11-12 (later): the owner's password box moved from the top of SDR HARDWARE to SERVER, its own block above
    //    ALL SERVERS; SDR HARDWARE keeps one "unlock under SERVER below" line. RESET sits beside SAVE FOR ALL.
    body: () => '[[MENU]] keeps ' + (onIcom() ? 'CENTRE and FIT' : 'VFO CENTRE, CENTRE and FIT') + ' at the top; under '
        + 'them, folded until you open one, are SDR HARDWARE (the receiver\u2019s own controls), DISPLAY, CONTROLS and ABOUT. '
        + 'In DISPLAY, under SPECTRUM, SIGNAL LABELS names the decoder to use on well-known signals in view \u2014 RTTY on DWD\u2019s '
        + '4583 kHz, WEFAX on Northwood\u2019s 4610, NAVTEX, DSC, FT8, time signals \u2014 at the foot of the spectrum, with your bookmarks, the receiver\u2019s and FM names '
        + 'learnt from RDS by name \u2014 click or tap a label to tune to it and open its decoder. A bookmark on one of them '
        + 'takes the label\u2019s place rather than adding a second. The search on the frequency card finds them too \u2014 type '
        + 'WEFAX, RTTY or NAVTEX, or filter by type, band and what is on air now with the chips under the results. '
        + (onIcom()
          ? 'On this Icom, SDR HARDWARE holds the radio\u2019s own controls: mode, filter, span, ATT, preamp, AGC, RF gain, and its noise '
            + 'blanker, noise reduction and notch. VibeSDR only listens through it \u2014 it never transmits. '
          : '')
        /* ★ 2026-10-30: the SDRplay AGC row (main.ts renderRspVagc) — only where it is drawn, i.e. an RSP on a server
         *  that reports the choice. Read from the page, so the card can never describe a row this receiver lacks. */
        + (onVagcRow()
          ? 'On this SDRplay RSP, the AGC row in SDR HARDWARE says which gain control runs it \u2014 VibeAGC, VibeSDR\u2019s own, or '
            + 'the SDRplay\u2019s own \u2014 and once the owner has unlocked the protected settings under SERVER, they can switch it there, live. '
          : '')
        + 'CONTROLS sets the colours of these controls and how see-through the panels are, what the mouse wheel does, and '
        + 'the game controller\u2019s guide and options.'
        + (serverShown()
          ? ' SERVER, below the categories, is where this receiver\u2019s owner types the password to unlock the protected '
            + 'radio controls, and then finds SERVER ADMIN and LOCK.'
          : '')
        + (saveAllShown()
          ? ' SAVE FOR ALL VIBESDR.NET SERVERS, under ALL SERVERS just above ABOUT, makes these settings, your controller '
            + 'mappings and bookmarks your default on every VibeSDR.net server \u2014 never the radio\u2019s hardware, which '
            + 'belongs to each server \u2014 and RESET beside it clears those defaults and puts this server\u2019s menu back to '
            + 'how it came. EXPORT SETTINGS under it saves them to a file for a server on its own address or a home network, '
            + 'which IMPORT SETTINGS there reads.'
          : ' EXPORT SETTINGS under ALL SERVERS, just above ABOUT, saves these settings, your controller mappings and '
            + 'bookmarks to a file; IMPORT SETTINGS on any other VibeServer\u2019s page sets it up the same.'),
  },
  {
    ids: ['mAudio'],
    title: 'The speaker button',
    // ★ An Icom has no squelch of ours and no raw IQ (body.icom hides both) — do not describe them there.
    body: () => onIcom()
      ? 'The speaker button [[@mAudio]] holds the audio tools: noise reduction and notch filters, working on the radio\u2019s own audio.'
      : 'The speaker button [[@mAudio]] holds the audio tools: noise reduction, notch filters and squelch — and raw IQ '
        + 'output where the receiver offers it.'
        + (abOffered() ? ' With VFO B on, each VFO has its own squelch row there, with its own AUTO SQUELCH and a MUTE (the '
          + 'other VFO moves to both ears), and under them a BALANCE between A and B to turn the louder one down — a broadcast '
          + 'station against an SSB contact. Its VFO A/B STEREO switch puts the lower VFO in your left ear and the higher '
          + 'in your right; off, both VFOs play in both ears.' : '')
        + binauralCopy(),
  },
  {
    ids: ['mChat'],
    title: 'CHAT',
    body: '[[CHAT]] is for receivers with a shared tuner — use it to ask before you tune, or to share a station you found.',
  },
  {
    // ★★ THE WHOLE ROW, NOT THE TEXT ALONE. #status (the KB/s · fps · ping · buf string) lives
    //    INSIDE #linkStats, which also carries the link bars and the SQL / SETTLING / OVERLOAD
    //    chips — and it is the ROW as a block that reads as "technical" to somebody who has just
    //    arrived. Lighting the container lights the thing they are actually looking at.
    // ★ #linkStats is written in the card's status line (#mLinkHost) — there is exactly one.
    ids: ['linkStats'],
    title: 'The connection line',
    body: 'The line at the bottom is how your connection is doing. Ping is how quickly the '
        + 'receiver answers, and buf is how much audio is held in hand to ride out the bumps. '
        + 'Lower is better, but VibeSDR buffers so a weaker connection still plays smoothly. '
        // ★ 2026-10-30: the SDRplay AGC readout rides this row (#rspAgcTag) — say what RF and IF mean here.
        + 'On an SDRplay radio it also shows RF and IF — the gain the AGC has chosen — and turns amber if the AGC '
        + 'gets stuck; the radio panel says what it is doing.',
  },
  {
    // ★ Stuart, 2026-09-28: the pill is "for Server Owners to diagnose their server at a glance, and
    //   if listeners have any issues they can quickly determine if the server is at fault or if
    //   their connection is at fault in conjunction with the signal meter at the bottom". It comes
    //   straight after the connection line because the two are read TOGETHER. Skipped by
    //   stepAvailable() on a server that draws no pill.
    ids: ['srvHealth'],
    title: 'SERVER HEALTH',
    body: 'The SERVER HEALTH pill [[@srvHealth]] shows how the receiver itself is coping — its '
        + 'processor, memory, temperature and power. It lets an owner check their server at a '
        + 'glance. If the audio breaks up, read it with the connection line at the bottom: a '
        + 'struggling pill means the server is the problem, a healthy pill with a poor connection '
        + 'line means it is your connection. A TORTOISE in the pill means the server is busy but running '
        + 'slower than it should: a tortoise with a FLAME means it is too hot and has slowed itself down to '
        + 'cool off; a tortoise with a LIGHTNING BOLT means its power supply cannot keep up and it has '
        + 'slowed itself down to cope. A plain tortoise means it has slowed down and cannot tell why. '
        // ★ V12 (2026-11-12): it tucks into the edge now, as the app's does (healthTuck.ts).
        + 'In the way? Flick it to the right, or press the › on its left, and it tucks into a small tab on the '
        + 'edge of the screen in its own colour; press the tab to bring it back. It tucks itself away while a '
        + 'decoder box is open, and comes back out on its own if the server gets into real trouble.',
  },
];

/** ★ Visible AND usable. `offsetParent` is null for a `display:none` control, and a disabled
 *  button is present but dead — #mChat is disabled on a receiver with no chat, which is exactly
 *  the case the brief says to skip rather than point at. */
function usable(id: string): HTMLElement | null {
  const el = document.getElementById(id);
  if (!el) return null;
  if ((el as HTMLButtonElement).disabled) return null;
  if (!el.getClientRects().length) return null;          // display:none, or collapsed by the layout
  return el;
}

function stepAvailable(s: Step): boolean {
  return s.ids.some((id) => !!usable(id));
}

// ── State ────────────────────────────────────────────────────────────────────

let idx = -1;                       // -1 = not running
let panel: HTMLDivElement | null = null;
let onKey: (() => void) | null = null;   // un-registers the tour's back (gamepad.ts pushBack)
let onOutside: ((e: Event) => void) | null = null;
let onResize: (() => void) | null = null;

// ── The breathing idiom ──────────────────────────────────────────────────────
// ★★ THE SAME VISUAL LANGUAGE AS .chatBreathing (index.html): an INSET box-shadow, not a border.
//    A real border changes the button's size, which would nudge every control beside it twice
//    every cycle — the wobble that rule was written for. Amber rather than the chat's blue,
//    because this is the page's own voice, not a message from another listener.
// ★ The style is injected from here rather than added to index.html because the tour lives
//   entirely in src/ — one file to delete if it is ever withdrawn.
const STYLE_ID = 'tutStyle';
function installStyle() {
  if (document.getElementById(STYLE_ID)) return;
  const st = document.createElement('style');
  st.id = STYLE_ID;
  st.textContent = `
@keyframes tutBreathe {
  from { box-shadow: inset 0 0 0 1px rgba(255,176,0,0), 0 0 0 rgba(255,176,0,0); }
  to   { box-shadow: inset 0 0 0 1px rgba(255,176,0,1), 0 0 10px rgba(255,176,0,.55); }
}
.tutBreathing { animation: tutBreathe 1.8s ease-in-out infinite alternate; }
@media (prefers-reduced-motion: reduce) {
  /* ★ Motion is a preference; being SHOWN which button is meant is not. Somebody who has asked
     for less movement still gets the glow, just held still. */
  .tutBreathing { animation: none; box-shadow: inset 0 0 0 1px rgba(255,176,0,.9), 0 0 10px rgba(255,176,0,.45); }
}
#tutBox {
  /* Absolute inside #wfWrap and riding on --decBoxBottom, exactly as #decBox does, so the panel
     clears the control card and the VTS bar without measuring either of them itself. */
  position: absolute; left: 14px; bottom: var(--decBoxBottom, 14px); z-index: 55;
  width: min(94vw, max(46vw, 380px), 560px);
  max-height: calc(100dvh - var(--decBoxBottom, 14px) - 24px);
  display: flex; flex-direction: column; overflow: hidden;
  background: var(--ov-panel96, rgba(8,6,2,0.96)); border: 1px solid var(--btn-border, #ffa000);
  border-radius: 10px; box-shadow: 0 12px 40px rgba(0,0,0,0.6);
  font-family: var(--mono, ui-monospace, monospace); color: var(--text, #e8e8e8);
}
#tutBox .tutHead {
  display: flex; align-items: baseline; gap: 8px; padding: 8px 10px;
  border-bottom: 1px solid rgba(255,160,0,.25);
}
#tutBox .tutTitle { color: var(--amber, #ffb000); font-size: 12px; letter-spacing: .06em; }
#tutBox .tutCount { margin-left: auto; font-size: 11px; opacity: .6; white-space: nowrap; }
#tutBox .tutBody { padding: 10px; font-size: 12px; line-height: 1.9; overflow-y: auto; scrollbar-gutter: stable; }
/* ★★★ THE BUTTON ITSELF, IN THE SENTENCE. Naming a control in prose asks the reader to hold a
   description in their head and then go hunting for something that matches it — and the glyphs
   are the worst case: a bare ‹ in a paragraph is punctuation, not a button (Stuart, 2026-09-22:
   "in the decoder box can we have visual representations of the actual buttons themselves").
   ★★ Drawn from the same tokens as the real control, so it is a picture of THAT button and not a
      generic key cap: --btn-bg, --btn-border, --btn-text, and .mBtn's 9px radius scaled down.
      If the receiver's palette changes, these change with it.
   ★ line-height above is raised to 1.9 so the chips do not crowd the lines they sit in. */
#tutBox .tutKey {
  display: inline-block; padding: 1px 7px; margin: 0 1px;
  background: var(--btn-bg, #1a1206); color: var(--btn-text, var(--amber, #ffb000));
  border: 1px solid var(--btn-border, var(--amber, #ffb000)); border-radius: 6px;
  font-family: inherit; font-size: 11px; line-height: 1.5; white-space: nowrap;
  vertical-align: baseline;
}
/* ★ A cloned glyph is sized for a 44px touch target; inside a sentence it takes the line's size. */
#tutBox .tutKey svg { width: 1.1em; height: 1.1em; vertical-align: -0.15em; display: inline-block; }
#tutBox .tutFoot {
  display: flex; gap: 8px; padding: 8px 10px; border-top: 1px solid rgba(255,160,0,.25);
  flex-wrap: wrap;
}
#tutBox .tutFoot button {
  font: 11px/1 var(--mono, ui-monospace, monospace); letter-spacing: .08em;
  padding: 8px 14px; border-radius: 7px; cursor: pointer;
  color: var(--amber, #ffb000); background: rgba(0,0,0,.5);
  border: 1px solid var(--btn-border, #ffa000);
}
#tutBox .tutFoot button[disabled] { opacity: .35; cursor: default; }
#tutBox .tutFoot .tutSkip { margin-left: auto; opacity: .75; }
`;
  document.head.appendChild(st);
}

/** ★★★ CLEAR BY SELECTOR, NOT BY A REMEMBERED LIST. A list of elements goes stale the moment
 *  something re-renders the card, and a control left breathing for the rest of the session is
 *  the exact "stuck glowing" fault this has to be immune to. Asking the DOM what is currently
 *  marked cannot miss one. */
function clearGlow() {
  for (const el of Array.from(document.querySelectorAll('.tutBreathing'))) {
    el.classList.remove('tutBreathing');
  }
}

function applyGlow(s: Step) {
  clearGlow();
  for (const id of s.ids) usable(id)?.classList.add('tutBreathing');
}

// ── The panel ────────────────────────────────────────────────────────────────

function render() {
  const s = STEPS[idx];
  if (!panel || !s) return;
  applyGlow(s);

  panel.textContent = '';

  const head = document.createElement('div');
  head.className = 'tutHead';
  const title = document.createElement('span');
  title.className = 'tutTitle';
  title.textContent = typeof s.title === 'function' ? s.title() : s.title;
  const count = document.createElement('span');
  count.className = 'tutCount';
  // ★ Counted over the steps that are ACTUALLY being shown on this receiver, not over all five —
  //   "3 of 5" on a tour that stops at four is a promise of a step that never comes.
  const shown = STEPS.filter(stepAvailable);
  count.textContent = `${shown.indexOf(s) + 1} of ${shown.length}`;
  head.append(title, count);

  const body = document.createElement('div');
  body.className = 'tutBody';
  /* ★★ BUILT, NOT PARSED. `[[…]]` in the copy becomes a chip, and every other character is set as
   *  TEXT — so the panel never takes a string as markup and there is nothing for a station name or
   *  a receiver's own wording to inject through. */
  for (const part of (typeof s.body === 'function' ? s.body() : s.body).split(/(\[\[[^\]]+\]\])/)) {
    if (!part) continue;
    if (part.startsWith('[[') && part.endsWith(']]')) {
      const tok = part.slice(2, -2);
      const key = document.createElement('span');
      key.className = 'tutKey';
      /* ★★★ `@id` TAKES THE PICTURE FROM THE BUTTON ITSELF rather than describing it twice. The
       *  speaker is an inline SVG and the mode button's caption is whatever this listener is
       *  actually in (NFM, WFM, DAB…), so a literal in the copy would be a drawing of a button
       *  that may not be the one on screen — the "one rule, two readers" shape, where the copy
       *  and the control drift apart and only the copy is wrong.
       *  ★ A DEEP CLONE of the live node, so it cannot be dragged out of the card it belongs to,
       *    and only from OUR OWN document — never from anything a receiver or a station sent.
       *  ★ Falls back to the token as text when the control is not on this page, so a chip is
       *    always drawn and the sentence never loses a word. */
      if (tok.startsWith('@')) {
        const src = document.getElementById(tok.slice(1));
        const svg = src?.querySelector('svg');
        if (svg) key.appendChild(svg.cloneNode(true));
        else key.textContent = (src?.textContent || '').trim() || tok.slice(1);
      } else {
        key.textContent = tok;
      }
      body.appendChild(key);
    } else {
      body.appendChild(document.createTextNode(part));
    }
  }

  const foot = document.createElement('div');
  foot.className = 'tutFoot';
  const back = document.createElement('button');
  back.type = 'button';
  back.textContent = 'BACK';
  const prev = find(idx - 1, -1);
  back.disabled = prev < 0;
  back.onclick = () => { const p = find(idx - 1, -1); if (p >= 0) { idx = p; render(); } };

  const next = document.createElement('button');
  next.type = 'button';
  const after = find(idx + 1, 1);
  next.textContent = after < 0 ? 'FINISH' : 'NEXT';
  next.onclick = () => {
    const n = find(idx + 1, 1);
    if (n < 0) endTutorial();
    else { idx = n; render(); }
  };

  const skip = document.createElement('button');
  skip.type = 'button';
  skip.className = 'tutSkip';
  skip.textContent = 'SKIP';
  skip.onclick = () => endTutorial();

  foot.append(back, next, skip);
  panel.append(head, body, foot);
}

/** First step from `from` in direction `dir` that has something to point at; -1 if none. */
function find(from: number, dir: 1 | -1): number {
  for (let i = from; i >= 0 && i < STEPS.length; i += dir) {
    if (stepAvailable(STEPS[i])) return i;
  }
  return -1;
}

export function tutorialRunning(): boolean { return idx >= 0; }

export function endTutorial() {
  // ★ Safe to call on a tour that is not running — the audio gate does exactly that every time it
  //   reappears. clearGlow() still runs regardless, because the one thing that must never survive
  //   is a control left breathing; only "seen" is conditional, so a stray call cannot rewrite it.
  const wasRunning = idx >= 0;
  idx = -1;
  clearGlow();
  panel?.remove();
  panel = null;
  if (onKey) { onKey(); onKey = null; }
  if (onOutside) { window.removeEventListener('pointerdown', onOutside, true); onOutside = null; }
  if (onResize) { window.removeEventListener('resize', onResize); onResize = null; }
  if (wasRunning) markSeen();
}

export function startTutorial() {
  // ★ Re-entrant on purpose: pressing the button while a tour is running restarts it rather than
  //   stacking a second panel on the first.
  if (idx >= 0) endTutorial();
  const first = find(0, 1);
  if (first < 0) return;                 // nothing on this layout to show — say nothing
  installStyle();
  markSeen();

  panel = document.createElement('div');
  panel.id = 'tutBox';
  // ★ V12 (R36S, no touchscreen): the tour's own box is where the D-pad moves — NEXT, BACK, SKIP — not the page under it.
  panel.dataset.navscope = '';
  // ★ Inside #wfWrap so --decBoxBottom means the same thing here as it does for #decBox; body is
  //   the fallback for any page that has not built the waterfall yet.
  (document.getElementById('wfWrap') || document.body).appendChild(panel);

  idx = first;
  render();

  // Back (Escape, Backspace, a pad's back) ends the tour.
  onKey = pushBack(() => endTutorial());

  // ★★ THE LAYOUT CAN CHANGE UNDER THE TOUR. Rotating a phone, or dragging a desktop window
  //    narrow, rearranges the card — and a control that goes away while lit would keep the class
  //    on a node nobody can see. Re-applying on resize both moves the glow to whatever is on
  //    screen now and, if the whole step has become unavailable, walks on to one that is not.
  onResize = () => {
    if (idx < 0) return;
    if (!stepAvailable(STEPS[idx])) {
      const n = find(idx + 1, 1);
      const p = n >= 0 ? n : find(idx - 1, -1);
      if (p < 0) { endTutorial(); return; }
      idx = p;
    }
    render();
  };
  window.addEventListener('resize', onResize);

  // ★★ A TAP OUTSIDE ENDS IT, but not the tap that STARTED it: the tour opens from inside the
  //    start screen's own gesture, and arming this immediately let that gesture's own pointerdown
  //    close the panel before it was drawn. Armed on the next tick, after the gesture is over.
  setTimeout(() => {
    if (idx < 0) return;
    onOutside = (e: Event) => {
      const t = e.target as Node | null;
      if (t && panel && panel.contains(t)) return;
      endTutorial();
    };
    window.addEventListener('pointerdown', onOutside, true);
  }, 0);

  // ★ Nothing may survive the page. A pagehide with a control still breathing is only visible
  //   after a bfcache restore, which is precisely when nobody would guess why.
  window.addEventListener('pagehide', () => { if (idx >= 0) endTutorial(); }, { once: true });
}
