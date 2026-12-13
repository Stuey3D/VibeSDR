/**
 * decoders.ts — /ws/dxcluster client (RTTY, NAVTEX, WEFAX, SSTV, FT8/FT4 spots).
 *
 * The decoders all run SERVER-SIDE in the shim — no WASM, no Emscripten, no DSP
 * in the browser. We attach, and it streams back decoded text / image lines /
 * spots. This is the same channel the old UberSDR skin used, so the framing is
 * long-established; the layouts below were read out of local_sdr_shim.cpp
 * (startDecoder :1770, startWefax :1794, startSstv :1844, emitSpot :1233).
 *
 * Wire formats (all binary except spots, which are JSON text):
 *
 *   FSK (RTTY / NAVTEX)
 *     0x01 | u64 BE timestamp | u32 BE length | UTF-8 text
 *     0x03 | u8 state
 *     0x07 | u32 BE clean | u32 BE repaired | u32 BE lost   NAVTEX: one message's FEC count, after its NNNN
 *            [| u32 BE agreed | u32 BE disagreed]          ★ beta96: both copies agreed / both valid but different
 *     0x08 | i16 BE signal | i16 BE noise (dBFS × 10)     ★ beta96 NAVTEX: a second's SNR slice, before its text
 *
 *   WEFAX
 *     0x01 | u32 BE line | u32 BE width | width bytes greyscale
 *     0x02 = image start,  0x03 = image stop
 *
 *   SSTV
 *     0x07 | u32 BE width | u32 BE height        image start
 *     0x01 | u32 BE y | u32 BE width | width*3 RGB
 *     0x02 | u16 BE len | name                   mode detected
 *     0x03 | 0x00 | u16 BE len | text            status
 *     0x04                                       sync
 *     0x05 | u32                                 complete
 *     0x08                                       redraw start
 *     0x09 | u32 y | u32 w | u8 rApid | u8 bApid | u8 n | n × (u8 apid | w grey)   ★★★ beta96 LRPT: the row's other channels
 *
 *   FT8 / FT4 (text frame)
 *     {"type":"digital_spot","data":{mode,callsign,snr,frequency,band,grid,how,country,timestamp}}
 *     {"type":"digital_spots_status","data":{scope:"band",modes:[{mode,state,dials,idle,shed,live}],budget}}   (V12 Band governor; beta91: CW, RTTY, PSKW chips and the 'paused' state)
 *     {"type":"band_skim","data":{windows:[{mode,lo,hi,state}],signals:[{mode,id,hz,snr,wpm,q,active,set,last,call,country,settings,text}]}}   (★★ beta92 BAND SKIMMER — src/services/bandSkim.ts)
 *
 *   CW ('cw' on the listener's audio, 'cwskim' on a segment of IQ around the dial — V12, vibe_cw_run.h)
 *     0x01 text (as RTTY — the primary signal, 'cw' only) · 0x03 | u8 state (0 nothing, 1 carriers, 3 decoding)
 *     {"type":"cw_signals","data":{skimmer,centre?,width?,primary,signals:[{id,hz,audio,wpm,snr,q,active,last,first,call,country,text}]}}
 *     {"type":"cw_spot","data":{callsign,frequency,audio,wpm,snr,how,country,timestamp}}
 *
 *   PSK31/63/125 and QPSK31/63 (beta91) ('psk' on the listener's audio — the signal nearest `centre` is ONE SIGNAL's —, 'pskskim' on IQ — V12,
 *   vibe_psk_run.h): CW's frames exactly, the list and spot named psk_ and carrying the mode instead of a speed
 *     {"type":"psk_signals","data":{skimmer,centre?,width?,primary,signals:[{id,hz,audio,baud,snr,imd,q,active,last,first,call,country,text}]}}
 *     {"type":"psk_spot","data":{callsign,frequency,audio,mode,snr,how,country,timestamp}}
 *   RTTY SKIMMER ('rttyskim' on IQ around the dial — V12 2026-11-14, vibe_rtty_skim_run.h): every RTTY signal across the
 *   segment, each with its own settings found for it. CW's list shape, plus each row's settings:
 *     {"type":"rtty_signals","data":{skimmer:true,centre,width,workers,primary:0,signals:[{id,hz,shift,set,baud,reverse,
 *        settings,snr,q,active,last,first,call,country,text}]}}   (set:false = "RTTY detected — waiting for parameter detection")
 *     {"type":"rtty_spot","data":{callsign,frequency,mode,snr,how,country,timestamp}}
 *   APRS ('aprs' on the listener's audio — V12, vibe_aprs_run.h; "baud_rate": 300 for HF)
 *     {"type":"aprs_packet","data":{key,from,kind,line,raw,lat?,lon?,to?,text?}}       each new packet
 *     {"type":"aprs_list","data":{baud,frames,repaired,dupes,stations:[…],messages:[…]}} every 2 s when changed, and to a joiner
 *     ★ V12 {"type":"aprs_frame","data":{from,to,ctl,fec,fixed?,sat?,len,hex,text,…}} every AX.25 frame (packet.ts);
 *       attach params {baud_rate, packet: auto|1200|9600|300, fx25, il2p} — docs/v12/AX25-9600-FX25-IL2P.md
 *   DSC ('dsc' — V12, maritime Digital Selective Calling, vibe_dsc_run.h)
 *     0x01 text (one readable line per call) · 0x03 | u8 state (0 listening, 1 a call coming in)
 *     {"type":"dsc_call","data":{id,utc,rf,repeat,format,category,level,self,…,lat?,lon?,line}} — see dsc.ts
 *
 *   SITOR-A ('sitora' — V12, the maritime ARQ teleprinter, vibe_sitora_run.h; see src/services/sitora.ts)
 *     0x01 text (both stations; each passage starts "[n · IDENT] ") · 0x03 | u8 link state (0 no signal … 7 ended)
 *     {"type":"sitora_status","data":{link,iss,master,heard,ids,numbers,idChecked,blocks,repeats,lost,combined,snr,offset}}
 *
 *   EAS / SAME ('same') and SELCAL ('selcal') — V12, decoders/same_decoder.h and selcal_decoder.h
 *     0x01 text (one line per alert / call) · 0x03 | u8 state (0 listening, 1 a header burst / a tone pair being read)
 *
 *   MFSK ('mfsk': MFSK16/32, OLIVIA, CONTESTIA and THOR on one key) — V12, decoders/textmodes.h; params {mode}
 *     0x01 text as it decodes · 0x03 | u8 (0 searching, 1 locked) · {"type":"textmode_status","data":{detected,hz}}
 *
 *   FELD HELL ('hell' — V12, decoders/feld_hell.h; drawn, not read — see src/services/feldHell.ts)
 *     0x02 a new picture · 0x01 | u32 line | u32 width | grey (WEFAX's line, re-sent as a strip fills) ·
 *     {"type":"hell_status","data":{hz,signal}}
 *
 *   JTTY ('jtty' — V12, the WSJT-X 3.2 keyboard mode, vibe_jtty_run.h)
 *     0x01 text (one line per finished message) · 0x03 | u8 state (0 listening, 3 signals being decoded)
 *     {"type":"jtty_signals","data":{signals:[{id,hz,audio,snr,q,active,last,first,frames,call,country,text}]}}
 *     {"type":"jtty_spot","data":{callsign,frequency,audio,snr,how,country,timestamp}} — see jtty.ts
 *
 * NB WEFAX and SSTV BOTH use 0x01 for a line, with different payloads — so
 * frames can only be parsed against the decoder currently attached. Never sniff.
 */

import { parseRttyTones, RTTY_TONES_OP, type RttyTones } from '../../../src/utils/rttyTones';   // ★★ b101 RTTY's tone line
import { xpdrSkimMsg } from '../../../src/services/xpdr';
import { CONSTELLATION_OP, constellationMsg } from '../../../src/services/constellation';   // ★★ beta98   // ★★★ beta97 the satellite skimmer's SKIM switch
import { parseSpotVia } from '../../../src/services/satTune';   // ★★★ beta97 spots via a satellite
import { withAuth, type AuthState } from './auth';
import { wsBase } from './origin';
import { guard, guardCallbacks, guardJson } from '../../../src/services/faultLog';
import { cwWpmRangeOf } from '../../../src/utils/cwFormat';
import { parseBandSkim, type BandSkim } from '../../../src/services/bandSkim';
import { parseCleanup, type CleanupStatus } from '../../../src/services/decoderInput';   // ★★★ b101 the clean-up strip   // ★★ beta92 the band skimmer's readable rows

export type DecoderMode = 'rtty' | 'rttyskim' | 'navtex' | 'wefax' | 'sstv' | 'rds' | 'time' | 'cw' | 'cwskim' | 'psk' | 'pskskim' | 'aprs' | 'dsc' | 'sitora' | 'same' | 'selcal' | 'mfsk' | 'hell' | 'jtty' | 'ncdxf' | 'balloon' | 'tones' | 'vor' | 'sarsat' | 'hfdl' | 'lrpt' | 'ale' | 'fctlm' | 'orbcomm' | 'xpdr' | 'paging' | null;

/** ★ V12 CW: one signal the server's CW engine is decoding (or heard recently). `hz` is RF; `audio` the tone (listener). */
export interface CwSignal {
  id: number; hz: number; audio: number; wpm: number; snr: number;
  q: 'high' | 'medium' | 'low' | 'poor'; active: boolean; last: number; first: number;
  call: string; country: string; text: string;
  /** ★ V12 (2026-10-29): the speed as a range (absent from an older server) — src/utils/cwFormat cwWpmText. */
  wpmLo?: number; wpmHi?: number;
  /** ★ PSK only: 31 or 63, and the IMD (dB, 0 = not measured). One list draws both decoders. */
  baud?: number; imd?: number; qpsk?: boolean;   // ★ beta91: qpsk = QPSK31 / QPSK63
  /** ★ RTTY skimmer only: its settings once found (set false = still waiting for parameter detection). */
  rtty?: { set: boolean; shift: number; baud: number; reverse: boolean; settings: string };
}
export interface CwList { skimmer: boolean; centre: number; width: number; primary: number; signals: CwSignal[] }
export interface CwSpot { callsign: string; frequency: number; audio: number; wpm: number; snr: number; how: string; country: string; timestamp: number; mode?: string;
  /** ★ V12 (2026-10-29): the speed as a range, as the rows. */
  wpmLo?: number; wpmHi?: number }

/** ★ V12 APRS: one new packet, as the server describes it. */
export interface AprsPacket { key: string; from: string; kind: string; line: string; raw: string; lat?: number; lon?: number; to?: string; text?: string }

export interface Spot {
  /** ★ V12: any mode the server decodes ("FT8", "FT4", "WSPR", "JS8", "FT2" …) — vibeserver.json `spotModes`. */
  mode: string;
  callsign: string;
  snr: number;
  frequency: number;   // RF Hz (dial + audio offset, computed server-side)
  band: string;        // e.g. "20m" — the shim works this out
  grid: string;        // Maidenhead, may be empty
  timestamp: number;   // ms
  /** ★ V12 (2026-10-27): JTTY and PSK say what the station was doing — "CQ", "QSO", "DE", "TEST" ("" otherwise). */
  how?: string;
  /** ★ …and every spot carries the call's country (the server's prefix table), "" when unknown. */
  country?: string;
  /** ★ V12 (R36S handheld "Align to FT8"): WSJT-X's DT in seconds — absent from an older server. */
  dt?: number;
  /** ★★ V12 beta94 (Stuart 11-25, UberSDR's "Message" column): the decoded message as sent — "CQ IW2FAC JN45",
   *  "ZL1RKO W9DHI -16", WSPR's "K1ABC FN42 37", a JS8 frame. Absent from an older server and from the skimmers (CW / RTTY
   *  read theirs from band_skim). Display only: the expanded row's message line. */
  msg?: string;
  /** ★★★ beta97 the satellite it was heard through ("JO-97") — set while the channel had a live Doppler lock; absent
   *  otherwise (src/services/satTune.ts spotViaText). The server holds such spots back from PSK Reporter. */
  via?: string;
}

/** ★★ V12 (R36S handheld "Set clock from <station>"): one time-station minute that passed its parity AND agreed with the
 *  one before it (time_decoder.h), stated as the station's UTC and this server's clock at the boundary — see
 *  vibe_decoder_host.h's onTime. A clock is set by applying (utcMs + rxDelayMs) − hostMs to "now". */
export interface TimeSync { station: string; utcMs: number; hostMs: number; rxDelayMs: number }

/** ★ V12 BAND GOVERNOR: one mode's state in Band (the spots box header's chips — {"type":"digital_spots_status"}). */
export interface SpotModeState { mode: string; state: 'active' | 'light' | 'idle' | 'shed' | 'off' | 'out' | 'paused'; dials: number; idle: number; shed: number; live: number }
export interface SpotsStatus { scope: 'band'; modes: SpotModeState[]; budget: number | null }

export interface DecoderCallbacks {
  /** Decoded characters (RTTY/NAVTEX), appended as they arrive. */
  onText?: (text: string) => void;
  /** Decoder lock/idle state (RTTY/NAVTEX). */
  onState?: (state: number) => void;
  /** ★ RTTY AUTO's tuning guide (server 0x06 | i16 BE): audio-pitch move in Hz (+ = up), 0 = fine. */
  onTuneHint?: (audioHz: number) => void;
  /** ★★ b101 RTTY's tone status (server 0x09 — src/utils/rttyTones.ts): searching, tones found, locked, or manual's tones.
   *  An older server never sends it. */
  onRttyTones?: (t: RttyTones) => void;
  /** ★ NAVTEX: the message just closed by NNNN, as the server's FEC counted it (0x07, 2026-10-05). */
  onNavtexFec?: (fec: { clean: number; repaired: number; lost: number; agreed?: number; disagreed?: number }) => void;
  /** ★ beta96 NAVTEX: a second's SNR slice (0x08) — signal and noise, dBFS (noise in the 100 Hz bit bandwidth). */
  onNavtexSlice?: (sigDb: number, noiseDb: number) => void;
  /** A new image is starting. height is 0 for WEFAX (it grows without bound). */
  onImageStart?: (width: number, height: number) => void;
  /** One image line. `rgb` is true for SSTV (3 bytes/px), false for WEFAX (grey). */
  onImageLine?: (y: number, width: number, px: Uint8Array, rgb: boolean) => void;
  onImageDone?: () => void;
  /** SSTV 0x08: the server is about to repaint the CURRENT picture with its slant/offset fixed. */
  onImageRedraw?: () => void;
  /** SSTV mode name, e.g. "Martin 1". */
  onSstvMode?: (name: string) => void;
  onStatus?: (text: string) => void;
  /** ★★★ b101 the server's clean-up status (the OTH-radar canceller) — the strip under a WEFAX picture. */
  onCleanup?: (c: CleanupStatus) => void;
  /** WEFAX transmission phase (server 0x04): 0 standing by, 1 start tone, 2 phasing, 3 receiving chart, 4 stop tone. */
  onWefaxPhase?: (phase: number) => void;
  /** An FT8/FT4 decode. */
  onSpot?: (spot: Spot) => void;
  /** ★ V12: a corroborated time-station minute (see TimeSync). */
  onTimeSync?: (t: TimeSync) => void;
  /** ★ V12: Band's per-mode state (active / light / idle / shed / off), when it changes and every 15 s. */
  onSpotsStatus?: (st: SpotsStatus) => void;
  /** ★★ beta92 BAND SKIMMER: the CW / RTTY windows and the signals they follow (≤ once a second while Band runs). */
  onBandSkim?: (sk: BandSkim) => void;
  /** ★ CW: the signals being decoded (at most once a second, only when changed). */
  onCwSignals?: (list: CwList) => void;
  /** ★ CW: a callsign heard identifying itself. */
  onCwSpot?: (spot: CwSpot) => void;
  /** ★ APRS (V12): the station list (raw data — tracks.ts aprsSanitise), and each new packet. */
  onAprsList?: (data: any) => void;
  onAprsPacket?: (p: AprsPacket) => void;
  /** ★ V12 every AX.25 frame, APRS or not (raw data — src/services/packet.ts parsePacketFrame). */
  onAprsFrame?: (data: unknown) => void;
  /** ★ JTTY: the stations list and a spot (as the server sent them — jtty.ts checks them). */
  onJttySignals?: (data: unknown) => void;
  /** ★ V12 balloons: the report (payloads, pictures, what RTTY / Horus found) on every report and every 5 s, and each
   *  SSDV picture as it grows (src/services/balloons.ts). */
  onBalloon?: (data: unknown) => void;
  onBalloonPicture?: (buf: ArrayBuffer) => void;
  /** ★★ beta98 THE CONSTELLATION CARD's frames (op 0xC5, src/services/constellation.ts) — only ever sent after constellation(true) */
  onConstellation?: (buf: ArrayBuffer) => void;
  /** ★ V12 NCDXF beacons: the grid and the last slot, every 10 s (src/services/ncdxf.ts). */
  onNcdxf?: (data: unknown) => void;
  /** ★ V12 DTMF + 5-tone: the status (amateur or not here, what runs) on attach and when the dial changes band (src/services/tones.ts). */
  onTones?: (data: unknown) => void;
  /** ★ V12 VOR / ILS: the status once a second (src/services/navaids.ts vorSanitise). */
  onVor?: (data: unknown) => void;
  /** ★ V12 406 MHz beacons: counts and the last burst's public fields (src/services/navaids.ts sarsatSanitise). */
  onSarsat?: (data: unknown) => void;
  onJttySpot?: (data: unknown) => void;
  /** ★ DSC: one call (its data as the server sent it — dsc.ts dscFromJson checks it). */
  onDscCall?: (data: unknown) => void;
  /** ★ SITOR-A: the link status (src/services/sitora.ts parseSitorStatus checks it). */
  onSitorStatus?: (data: unknown) => void;
  onHfdlStatus?: (data: unknown) => void;   // ★ V12 HFDL: {msgs, bursts, detections}
  onLrptStatus?: (data: unknown) => void;
  /** ★★★ beta96 METEOR LRPT: a preview row's OTHER channels (0x09, src/utils/lrptChannels.ts) — the viewer's channel picker */
  onLrptChanRow?: (frame: Uint8Array) => void;
  /** ★ V12 METEOR LRPT's map outline for the live preview ({"type":"lrpt_geo"}) — src/utils/lrptOutline.ts */
  onLrptGeo?: (data: unknown) => void;
  /** ★★ 2026-11-24 ORBCOMM: orbcomm_status / orbcomm_pkt (src/services/orbcomm.ts parses them) — the SATELLITE box */
  onOrbcomm?: (type: 'orbcomm_status' | 'orbcomm_pkt', data: unknown) => void;
  /** ★★★ beta94 THE TRANSPONDER FINDER: xpdr_status (src/services/xpdr.ts parses it) — the SATELLITE box and the waterfall */
  onXpdr?: (data: unknown) => void;
  onSatTlm?: (data: unknown) => void;   // ★ SATELLITE-BEST 1.3: fctlm_status / sat_tlm (src/services/satellites.ts parseSatTelemetry)   // ★ V12 METEOR LRPT: src/services/lrpt.ts LrptStatus
  /** ★ MFSK / OLIVIA / THOR: what AUTO locked and where (src/services/textModes.ts parseTextModeStatus checks it). */
  onTextModeStatus?: (data: unknown) => void;
  onAleStatus?: (data: unknown) => void;
  onPagingStatus?: (data: unknown) => void;   // ★★★ b104 PAGE: {mode, detected, pages, rate, short} on change   // ★ V12 2G HF ALE: {"words","offset","last"} while a transmission is read
  /** ★ V12 FELD HELL: {hz, signal} when it changes (feldHell.ts parseHellStatus); its lines come through onImageLine. */
  onHellStatus?: (data: unknown) => void;
  /** ★★ The server REFUSED a decoder — most often because every decoder slot on the box is in use.
   *  `message` is the server's own words, shown as they are (one definition, every client). */
  onRefused?: (message: string, what: 'decoder' | 'spots') => void;
  onOpen?: () => void;
  onClose?: () => void;
}

/** Attach parameters. Defaults match the shim's own (startDecoder). */
export interface DecoderParams {
  center_frequency?: number;
  shift?: number;
  baud_rate?: number;
  encoding?: string;
  framing?: string;
  inverted?: boolean;
  // WEFAX
  lpm?: number;
  image_width?: number;
  carrier?: number;
  deviation?: number;
  use_phasing?: boolean;
  auto_start?: boolean;
  auto_stop?: boolean;
  // CW skimmer: the segment around the dial, Hz
  width?: number;
  // DSC: 'hf' (with center_frequency, the tones' audio centre) or 'vhf' (channel 70 on NFM)
  band?: string;
}

/** The shim's extension names. */
const EXT: Record<Exclude<DecoderMode, null>, string> = {
  rtty: 'fsk',
  // ★ Not an audio decoder — attaching 'rds' turns on the extended RDS stream. It goes
  // through the decoder path deliberately: selecting it IS the toggle, so the cost is paid
  // only while it is open (see briefs/BRIEF-rds-receiver.md).
  rds: 'rds',
  navtex: 'navtex',
  wefax: 'wefax',
  sstv: 'sstv',
  // ★ The time signals. One extension; WHICH station is a parameter, exactly as RTTY's shift and
  //   baud are — they share a decoder and differ only in how the seconds are marked.
  time: 'time',
  // ★ V12 CW: the listener's passband, or a skimmer over a segment around the dial (one engine on the server).
  cw: 'cw',
  cwskim: 'cwskim',
  // ★ V12 PSK31/63: the same two views (decoders/psk_skimmer.h on the server).
  psk: 'psk',
  pskskim: 'pskskim',
  // ★ V12 the RTTY skimmer: every RTTY signal across a segment around the dial, each with its own settings
  rttyskim: 'rttyskim',
  // ★ V12 APRS — 1200 Bd VHF / 300 Bd HF ("baud_rate")
  aprs: 'aprs',
  // ★ V12 DSC: MF/HF on SSB or VHF channel 70 on NFM — which is a parameter ("band"), as the time station is.
  dsc: 'dsc',
  sitora: 'sitora',
  // ★ V12 EAS / SAME and SELCAL: nothing to set (47 CFR § 11.31 and ICAO's 32 tones fix everything).
  same: 'same',
  selcal: 'selcal',
  // ★ V12 HFDL on the listener's USB dial (vibe_hfdl_run.h): nothing to set
  hfdl: 'hfdl',
  // ★ V12 the MFSK keyboard modes: "mode" = one of the server's own ids (textModes.ts), AUTO otherwise
  mfsk: 'mfsk',   // ★ ONE key: MFSK16/32, OLIVIA, CONTESTIA and THOR
  // ★ V12 FELD HELL: nothing to set — the tone is found
  hell: 'hell',
  // ★ V12 JTTY: every JTTY signal in the listener's passband — nothing to set.
  jtty: 'jtty',
  ncdxf: 'ncdxf',   // ★ V12 the NCDXF / IARU beacon tracker (vibe_ncdxf_run.h)
  balloon: 'balloon',   // ★ V12 balloons: UKHAS RTTY, Horus Binary, SSDV (vibe_balloon_run.h)
  tones: 'tones',       // ★ V12 DTMF + 5-tone selective calling (vibe_tones_run.h)
  fctlm: 'fctlm',       // ★ SATELLITE-BEST 1.2: AO-73's FUNcube telemetry (attached by a SATELLITE pick only)
  orbcomm: 'orbcomm',   // ★★ 2026-11-24 ORBCOMM housekeeping, subscriber messages raw only (attached by a SATELLITE pick only)
  xpdr: 'xpdr',         // ★★★ beta94 the transponder finder: every CW and voice signal on a linear transponder (a SATELLITE pick only)
  lrpt: 'lrpt',         // ★ V12 METEOR-M LRPT weather-satellite pictures (vibe_lrpt_run.h): "symbol_rate" etc.
  vor: 'vor',           // ★ V12 VOR / ILS (vibe_nav_run.h)
  sarsat: 'sarsat',     // ★ V12 406 MHz beacons (vibe_sarsat_run.h)
  ale: 'ale',           // ★ V12 2G HF ALE (decoders/ale_decoder.h): nothing to set
  paging: 'paging',     // ★★★ b104 POCSAG / FLEX (vibe_paging_run.h) — offered only to a listener hwinfo names (vibe_paging_gate.h)
};

export class DecoderClient {
  private ws: WebSocket | null = null;
  private url: string;
  private cb: DecoderCallbacks;
  private closedByUs = false;
  /** The parameters the current decoder was attached with, so a reconnect restores it exactly. */
  private params: DecoderParams = {};
  /** What's attached — REQUIRED to parse frames (0x01 is ambiguous). */
  private mode: DecoderMode = null;
  private spotsOn = false;
  /** ★ V12: 'single' (the listener's audio, FT8 + FT4 as ever) or 'band' (the band's IQ slice, every mode on its dial). */
  private spotScope: 'single' | 'band' = 'single';
  /** ★★ V12 — WHICH VFO each runs on (decode on either VFO, 2026-10-27): fixed when it is started, re-asserted with it on
   *  a reconnect. 'B' goes on the wire as "vfo":"B"; A sends nothing, exactly what every older server understands. */
  private decVfo: 'A' | 'B' = 'A';
  private spotsVfo: 'A' | 'B' = 'A';
  /** connect() has been called (the page is live) — the socket itself opens only when wanted, see _sync. */
  private enabled = false;
  private idleTimer: ReturnType<typeof setTimeout> | null = null;
  private retryTimer: ReturnType<typeof setTimeout> | null = null;

  constructor(host: string, auth: AuthState, cb: DecoderCallbacks, sessionId = '') {
    // ★ Same rule as every other URL: an https page cannot open a ws:// socket. See origin.ts.
    // ★★★ WITH THE SESSION ID, like the spectrum and audio sockets. This socket carried none, so on
    //     a per-VFO server the decoders could not tell WHOSE audio to decode and fell back to "the
    //     first listener": another listener's WEFAX replaced your RTTY, and FT8 decoded somebody
    //     else's frequency (Pi 500, 2026-09-30). The app has always sent it.
    const q = sessionId ? `/ws/dxcluster?user_session_id=${encodeURIComponent(sessionId)}` : '/ws/dxcluster';
    this.url = `${wsBase(host)}${withAuth(q, auth)}`;
    this.cb = guardCallbacks('web-ui', cb);   // ★ a decoder panel that throws stays its own problem
  }

  /* ★★★ OPENED ONLY WHILE SOMETHING IS RUNNING (Stuart, 2026-10-10: "make the connection as efficient as possible,
   *  minimal data rate"; "light everywhere — light on CPU on client and server and light on data"). This socket was
   *  opened at page load and held for the life of the page, whether or not a decoder was ever started:
   *   • behind the Cloudflare tunnel it carried nothing, was cut at ~100 s idle and reconnected for ever — the
   *     console "as long as my arm";
   *   • on a shared dial the server MIRRORS a running decoder to every decoder socket, and this client throws
   *     frames away unless a decoder of its OWN is attached (_handleBinary) — data and server work for nothing;
   *   • one more socket, thread and peer per listener on the server, for most listeners who never decode.
   *  Now: connect() only enables. The socket opens when a decoder is attached or spots switched on, and closes
   *  IDLE_CLOSE_MS after the last one stops (a grace, so switching RTTY → NAVTEX does not reconnect). Callers are
   *  unchanged — attach/detach/setSpots drive it. */
  connect() {
    this.enabled = true;
    this._sync();
  }

  private static readonly IDLE_CLOSE_MS = 8000;
  private _wanted() { return this.enabled && (this.mode !== null || this.spotsOn); }
  private _sync() {
    if (this._wanted()) {
      if (this.idleTimer !== null) { clearTimeout(this.idleTimer); this.idleTimer = null; }
      if (!this.ws && this.retryTimer === null) this._open();
    } else if (this.ws && this.idleTimer === null) {
      this.idleTimer = setTimeout(() => {
        this.idleTimer = null;
        if (!this._wanted()) this._drop();
      }, DecoderClient.IDLE_CLOSE_MS);
    }
  }
  private _drop() {
    const ws = this.ws;
    this.ws = null;
    if (ws) { ws.onclose = null; ws.onmessage = null; ws.onerror = null; try { ws.close(); } catch { /* gone */ } }
  }

  private _open() {
    this.closedByUs = false;
    const ws = new WebSocket(this.url);
    ws.binaryType = 'arraybuffer';
    this.ws = ws;
    ws.onopen = () => {
      this.cb.onOpen?.();
      // Re-assert across reconnects — the shim keeps no per-client state.
      // ★★★ WITH THE PARAMETERS, and that was the bug: this re-attached the MODE alone, so every
      //     reconnect silently reverted the decoder to the server's DEFAULTS. Selecting RWM gave
      //     "[RWM] reading the minute" and then, moments later, "[MSF] …" — the station had been
      //     thrown away and msf is the default (Stuart, 2026-08-11).
      //     ★★ It was never specific to the time decoder: RTTY's shift, baud, encoding and
      //        inversion, and WEFAX's LPM, were dropped the same way and silently reverted. The
      //        time decoder only made it VISIBLE, because it prints the station's name.
      if (this.mode) this._sendAttach(this.mode, this.params);
      if (this.spotsOn) this._send(this._spotsMsg());
    };
    // ★ Guarded per message — dropped, counted and logged (faultLog), never silent.
    ws.onmessage = (e) => {
      if (typeof e.data === 'string') this._handleText(e.data);
      else {
        const buf = e.data as ArrayBuffer;
        guard('web-decoder', 'binary', () => this._handleBinary(buf), `len=${buf.byteLength}`);
      }
    };
    ws.onclose = () => {
      if (this.ws !== ws) return;          // superseded or dropped on purpose
      this.ws = null;
      this.cb.onClose?.();
      // ★ Reconnect only while something still needs it — an idle page leaves it closed.
      if (!this.closedByUs && this._wanted() && this.retryTimer === null) {
        this.retryTimer = setTimeout(() => { this.retryTimer = null; if (this._wanted() && !this.ws) this._open(); }, 3000);
      }
    };
    ws.onerror = () => {};
  }

  close() {
    this.closedByUs = true;
    this.enabled = false;
    if (this.idleTimer !== null) { clearTimeout(this.idleTimer); this.idleTimer = null; }
    if (this.retryTimer !== null) { clearTimeout(this.retryTimer); this.retryTimer = null; }
    this._drop();
  }

  /** ★★★ beta94 the transponder finder's LISTEN: VFO A follows that row ("" = stop following). Only while it is attached. */
  xpdrFollow(id: string) {
    if (this.mode !== 'xpdr') return;
    this._send({ type: 'xpdr_follow', id: id.slice(0, 12) });
  }
  /** ★★★ beta97 the SATELLITE box's SKIM switch: the finder's FT8 / FT4 skimmer on or off. Only while it is attached. */
  xpdrSkim(on: boolean) {
    if (this.mode !== 'xpdr') return;
    this._send(xpdrSkimMsg(on));
  }
  /** ★★ beta98 THE CONSTELLATION CARD is open (on) or not: the server sends its frames to THIS socket only while on. Kept,
   *  so a reconnect or a new attach asks again (the server forgets a socket that went). */
  constellation(on: boolean) {
    if (on === this.constOn) return;
    this.constOn = on;
    this._send({ ...constellationMsg(on), ...(this.decVfo === 'B' ? { vfo: 'B' } : {}) });
  }
  private constOn = false;
  private _send(o: Record<string, unknown>) {
    const ws = this.ws;
    if (ws && ws.readyState === WebSocket.OPEN) ws.send(JSON.stringify(o));
  }

  private _sendAttach(mode: Exclude<DecoderMode, null>, params: DecoderParams = {}) {
    this._send({ type: 'audio_extension_attach', extension_name: this.extOverride || EXT[mode], ...params, ...(this.decVfo === 'B' ? { vfo: 'B' } : {}) });
  }
  /** ★★★ SHARED DECODERS (2026-11-24): the server's own extension name when the page FOLLOWS the room's decoder — a time
   *  station the app started is 'msf' on the wire, where this page sends 'time' + station; joining needs the very name.
   *  '' = the mode's own (EXT). Kept for reconnects; cleared by an ordinary attach. */
  private extOverride = '';

  /** Attach a decoder (detaching whatever was running). `vfo` — the VFO it runs on (V12 VFO A/B); omitted = the one it
   *  already runs on (a re-attach for new settings stays where it is). `ext` — the server's extension name to send instead
   *  of the mode's own (following the room's decoder: sharedDecoders.ts). */
  attach(mode: Exclude<DecoderMode, null>, params: DecoderParams = {}, vfo?: 'A' | 'B', ext = '') {
    if (vfo) this.decVfo = vfo;
    this.mode = mode;
    this.extOverride = /^[a-z0-9]{1,16}$/.test(ext) ? ext : '';
    // ★ Remembered so a reconnect can re-assert the SAME decoder, not the default one.
    this.params = params;
    if (this.ws?.readyState === WebSocket.OPEN) this._sendAttach(mode, params);
    else this._sync();                     // opening: onopen re-asserts mode + params
  }

  /** ★★★ SHARED DECODERS: the room's run this socket already holds changed settings (somebody else changed them) — remember
   *  them, so a reconnect re-asserts exactly that run; nothing is sent now. */
  noteAttached(mode: Exclude<DecoderMode, null>, params: DecoderParams, ext: string) {
    if (!this.mode) return;   // ★ only while a decoder is attached here (the caller checks it is this box's)
    this.mode = mode;
    this.params = params;
    this.extOverride = /^[a-z0-9]{1,16}$/.test(ext) ? ext : '';
  }
  /** …and the room's spots run moved between Single and Band: remembered for a reconnect, nothing sent. */
  noteSpotsScope(scope: 'single' | 'band') { if (this.spotsOn) this.spotScope = scope; }

  detach() {
    if (!this.mode) return;
    this.mode = null;
    this.params = {};
    this._send({ type: 'audio_extension_detach' });
    this._sync();
  }

  /** FT8/FT4 spots run independently of the text/image decoders. */
  /** ★ The subscribe message. Single sends no scope at all — exactly what every older server understands. */
  private _spotsMsg() {
    const v = this.spotsVfo === 'B' ? { vfo: 'B' } : {};
    return this.spotScope === 'band' ? { type: 'subscribe_digital_spots', scope: 'band', ...v } : { type: 'subscribe_digital_spots', ...v };
  }
  /** `vfo` — the VFO the spots run on (V12 VFO A/B); omitted = where they already run. */
  setSpots(on: boolean, scope: 'single' | 'band' = 'single', vfo?: 'A' | 'B') {
    if (this.spotsOn === on && (!on || (this.spotScope === scope && (!vfo || vfo === this.spotsVfo)))) return;
    const was = this.spotsOn;
    this.spotsOn = on;
    if (on) { this.spotScope = scope; if (vfo) this.spotsVfo = vfo; }
    // ★ Single ↔ Band: one subscribe with the new scope — the server replaces the run and keeps the slot.
    if (this.ws?.readyState === WebSocket.OPEN) this._send(on ? this._spotsMsg() : { type: 'unsubscribe_digital_spots' });
    void was;
    this._sync();                          // opening: onopen subscribes
  }

  get attached(): DecoderMode { return this.mode; }
  /** ★ V12: the VFO the decoder / the spots run on (meaningful only while they run). */
  get decoderVfo(): 'A' | 'B' { return this.decVfo; }
  get spotsVfoNow(): 'A' | 'B' { return this.spotsVfo; }
  get spotsEnabled(): boolean { return this.spotsOn; }
  /** 'single' / 'band' while spots run, null otherwise. */
  get spotsScope(): 'single' | 'band' | null { return this.spotsOn ? this.spotScope : null; }

  // ── Inbound ────────────────────────────────────────────────────────────────

  private _handleText(raw: string) {
    guardJson('web-decoder', raw, (m) => this._handleMessage(m));
  }

  private _handleMessage(msg: any) {
    // ★★ beta98 a (re)attached decoder: the card's ask again — a reconnected socket is a new subscriber to the server
    if (msg.type === 'audio_extension_attached' && this.constOn) this._send({ ...constellationMsg(true), ...(this.decVfo === 'B' ? { vfo: 'B' } : {}) });
    // ★★★ b101 the server's own clean-up stages on this decoder's IQ (the OTH-radar canceller): the strip's state
    if (msg.type === 'decoder_note') { const c = parseCleanup(msg); if (c) this.cb.onCleanup?.(c); return; }
    if (msg.type === 'decoder_refused') {
      // ★★ FORGET WHAT WAS REFUSED, so a reconnect does not ask again and again: the onopen handler
      //    re-asserts `mode` and `spotsOn`, which is exactly right for a decoder that was RUNNING and
      //    exactly wrong for one the server said no to. The listener asks again when they choose to.
      const what = msg.what === 'spots' ? 'spots' : 'decoder';
      if (what === 'spots') this.spotsOn = false; else { this.mode = null; this.params = {}; }
      this._sync();
      this.cb.onRefused?.(String(msg.message || 'The server could not start that decoder.'), what);
      return;
    }
    if ((msg.type === 'cw_signals' || msg.type === 'psk_signals' || msg.type === 'rtty_signals') && msg.data && Array.isArray(msg.data.signals)) {
      const psk = msg.type === 'psk_signals', rtty = msg.type === 'rtty_signals';
      if (rtty ? this.mode !== 'rttyskim' : psk ? this.mode !== 'psk' && this.mode !== 'pskskim' : this.mode !== 'cw' && this.mode !== 'cwskim') return;
      const d = msg.data;
      const str = (v: unknown, n: number) => (typeof v === 'string' ? v.slice(0, n) : '');
      const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
      const q = (v: unknown): CwSignal['q'] => (v === 'high' || v === 'medium' || v === 'low' ? v : 'poor');
      this.cb.onCwSignals?.({
        skimmer: d.skimmer === true, centre: num(d.centre), width: num(d.width), primary: num(d.primary),
        signals: d.signals.slice(0, 80).map((x: any) => ({
          id: num(x?.id), hz: num(x?.hz), audio: num(x?.audio), wpm: num(x?.wpm), snr: num(x?.snr), q: q(x?.q),
          active: x?.active === true, last: num(x?.last), first: num(x?.first),
          call: str(x?.call, 16), country: str(x?.country, 40), text: str(x?.text, 160),
          ...(psk || rtty ? {} : cwWpmRangeOf(x)),
          ...(psk ? { baud: num(x?.baud) > 100 ? 125 : num(x?.baud) > 40 ? 63 : 31, imd: num(x?.imd), qpsk: x?.qpsk === true } : {}),   // ★ beta91: PSK125, QPSK31/63
          ...(rtty ? { rtty: { set: x?.set === true, shift: num(x?.shift), baud: num(x?.baud), reverse: x?.reverse === true,
                               settings: str(x?.settings, 40) } } : {}),
        })),
      });
      return;
    }
    if (msg.type === 'aprs_list' && msg.data) {
      if (this.mode !== 'aprs') return;
      this.cb.onAprsList?.(msg.data);
      return;
    }
    if (msg.type === 'aprs_frame' && msg.data) {
      if (this.mode !== 'aprs') return;
      this.cb.onAprsFrame?.(msg.data);
      return;
    }
    if (msg.type === 'aprs_packet' && msg.data) {
      if (this.mode !== 'aprs') return;
      const d = msg.data;
      const s = (v: unknown, n: number) => (typeof v === 'string' ? v.slice(0, n) : '');
      const n = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : undefined);
      if (!s(d.key, 40)) return;
      this.cb.onAprsPacket?.({ key: s(d.key, 40), from: s(d.from, 16), kind: s(d.kind, 14), line: s(d.line, 300), raw: s(d.raw, 400),
                               lat: n(d.lat), lon: n(d.lon), to: s(d.to, 12) || undefined, text: s(d.text, 200) || undefined });
      return;
    }
    if (msg.type === 'balloon' && msg.data) {
      if (this.mode !== 'balloon') return;
      this.cb.onBalloon?.(msg.data);
      return;
    }
    if (msg.type === 'tones' && msg.data) {
      if (this.mode !== 'tones') return;
      this.cb.onTones?.(msg.data);
      return;
    }
    if (msg.type === 'vor' && msg.data) {
      if (this.mode !== 'vor') return;
      this.cb.onVor?.(msg.data);
      return;
    }
    if (msg.type === 'sarsat' && msg.data) {
      if (this.mode !== 'sarsat') return;
      this.cb.onSarsat?.(msg.data);
      return;
    }
    if (msg.type === 'ncdxf' && msg.data) {
      if (this.mode !== 'ncdxf') return;
      this.cb.onNcdxf?.(msg.data);
      return;
    }
    if ((msg.type === 'jtty_signals' || msg.type === 'jtty_spot') && msg.data) {
      if (this.mode !== 'jtty') return;
      if (msg.type === 'jtty_signals') this.cb.onJttySignals?.(msg.data); else this.cb.onJttySpot?.(msg.data);
      return;
    }
    if (msg.type === 'paging_status' && msg.data) {
      if (this.mode !== 'paging') return;
      this.cb.onPagingStatus?.(msg.data);
      return;
    }
    if (msg.type === 'ale_status' && msg.data) {
      if (this.mode !== 'ale') return;
      this.cb.onAleStatus?.(msg.data);
      return;
    }
    if (msg.type === 'textmode_status' && msg.data) {
      if (this.mode !== 'mfsk') return;
      this.cb.onTextModeStatus?.(msg.data);
      return;
    }
    if (msg.type === 'hell_status' && msg.data) {
      if (this.mode !== 'hell') return;
      this.cb.onHellStatus?.(msg.data);
      return;
    }
    if (msg.type === 'xpdr_status' && msg.data) {
      // ★★★ beta94 the transponder finder — only while OUR finder is attached
      if (this.mode !== 'xpdr') return;
      this.cb.onXpdr?.(msg.data);
      return;
    }
    if ((msg.type === 'orbcomm_status' || msg.type === 'orbcomm_pkt') && msg.data) {
      // ★★ 2026-11-24 ORBCOMM — only while OUR ORBCOMM decoder is attached
      if (this.mode !== 'orbcomm') return;
      this.cb.onOrbcomm?.(msg.type, msg.data);
      return;
    }
    if ((msg.type === 'fctlm_status' || msg.type === 'sat_tlm') && msg.data) {
      // ★ SATELLITE-BEST 1.2/1.3: fctlm's counts, and a frame's values (sat_tlm — also from aprs: APRS T#, SONATE-2)
      //   ★★★ beta94 …and from the transponder finder when its span holds the bird's FUNcube telemetry (JO-97, AO-73)
      if (this.mode !== 'fctlm' && this.mode !== 'xpdr' && !(msg.type === 'sat_tlm' && this.mode === 'aprs')) return;
      this.cb.onSatTlm?.(msg.data);
      return;
    }
    if (msg.type === 'lrpt_status' && msg.data) {
      if (this.mode !== 'lrpt') return;
      this.cb.onLrptStatus?.(msg.data);
      return;
    }
    if (msg.type === 'lrpt_geo' && msg.data) {
      if (this.mode !== 'lrpt') return;
      this.cb.onLrptGeo?.(msg.data);
      return;
    }
    if (msg.type === 'hfdl_status' && msg.data) {
      if (this.mode !== 'hfdl') return;
      this.cb.onHfdlStatus?.(msg.data);
      return;
    }
    if (msg.type === 'sitora_status' && msg.data) {
      if (this.mode !== 'sitora') return;
      this.cb.onSitorStatus?.(msg.data);
      return;
    }
    if (msg.type === 'dsc_call' && msg.data) {
      if (this.mode !== 'dsc') return;
      this.cb.onDscCall?.(msg.data);
      return;
    }
    if ((msg.type === 'cw_spot' || msg.type === 'psk_spot' || msg.type === 'rtty_spot') && msg.data) {
      const d = msg.data;
      if (typeof d.callsign !== 'string' || !d.callsign) return;
      const psk = msg.type === 'psk_spot', rtty = msg.type === 'rtty_spot';
      if (rtty ? this.mode !== 'rttyskim' : psk ? this.mode !== 'psk' && this.mode !== 'pskskim' : this.mode !== 'cw' && this.mode !== 'cwskim') return;
      this.cb.onCwSpot?.({
        callsign: d.callsign.slice(0, 16), frequency: Number(d.frequency) || 0, audio: Number(d.audio) || 0,
        wpm: Number(d.wpm) || 0, snr: Number(d.snr) || 0, how: String(d.how || '').slice(0, 8),
        country: String(d.country || '').slice(0, 40), timestamp: Number(d.timestamp) || Date.now(),
        ...(psk || rtty ? {} : cwWpmRangeOf(d)),
        ...(psk ? { mode: ['BPSK63', 'BPSK125', 'QPSK31', 'QPSK63'].includes(d.mode) ? d.mode : 'BPSK31' } : {}),   // ★ beta91: + PSK125, QPSK31/63
        ...(rtty ? { mode: typeof d.mode === 'string' ? d.mode.replace(/[^0-9A-Za-z /.]/g, '').slice(0, 16) || 'RTTY' : 'RTTY' } : {}),
      });
      return;
    }
    if (msg.type === 'digital_spot' && msg.data) {
      const d = msg.data;
      this.cb.onSpot?.({
        // ★ Any mode the server names, kept to a mode's alphabet (it is printed into the list and the map).
        mode: (typeof d.mode === 'string' ? d.mode.replace(/[^0-9A-Za-z+-]/g, '').slice(0, 12) : '') || 'FT8',
        callsign: d.callsign ?? '',
        snr: d.snr ?? 0,
        frequency: d.frequency ?? 0,
        band: d.band ?? '',
        grid: d.grid ?? '',
        timestamp: d.timestamp ?? Date.now(),
        how: typeof d.how === 'string' ? d.how.replace(/[^A-Z]/g, '').slice(0, 8) : '',
        country: typeof d.country === 'string' ? d.country.replace(/[^ -~]/g, '').slice(0, 40) : '',
        ...(typeof d.dt === 'number' && Number.isFinite(d.dt) ? { dt: d.dt } : {}),
        // ★★ beta94 off the air: printable ASCII, bounded (the server cuts at 48; 64 here leaves room, never trusts it)
        ...(typeof d.msg === 'string' && d.msg.replace(/[^ -~]/g, '').trim() ? { msg: d.msg.replace(/[^ -~]/g, '').trim().slice(0, 64) } : {}),
        ...(parseSpotVia(d.via) ? { via: parseSpotVia(d.via) } : {}),   // ★★★ beta97 via a satellite
      });
    }
    if (msg.type === 'time_sync' && msg.data) {
      const d = msg.data;
      const n = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : NaN);
      const t = { station: typeof d.station === 'string' ? d.station.replace(/[^A-Z0-9/]/g, '').slice(0, 12) : '',
                  utcMs: n(d.utcMs), hostMs: n(d.hostMs), rxDelayMs: n(d.rxDelayMs) };
      if (t.station && Number.isFinite(t.utcMs) && Number.isFinite(t.hostMs)) this.cb.onTimeSync?.({ ...t, rxDelayMs: Number.isFinite(t.rxDelayMs) ? t.rxDelayMs : 0 });
      return;
    }
    if (msg.type === 'digital_spots_status' && msg.data && Array.isArray(msg.data.modes)) {
      // ★ Off the server, so bounded and checked: a state not in the five is dropped, names kept to a mode's alphabet.
      const ok = ['active', 'light', 'idle', 'shed', 'off', 'out', 'paused'];   // ★ 'out': its slice is beyond this radio's capture · ★ V12 beta91 'paused': CW / RTTY / wide PSK waiting while the decode is behind
      const n = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) && v >= 0 ? Math.floor(v) : 0);
      const modes = msg.data.modes.slice(0, 16).filter((m: any) => m && typeof m.mode === 'string' && ok.includes(m.state))
        .map((m: any) => ({ mode: m.mode.replace(/[^0-9A-Za-z+-]/g, '').slice(0, 12), state: m.state, dials: n(m.dials), idle: n(m.idle), shed: n(m.shed), live: n(m.live) }));
      const b = msg.data.budget;
      this.cb.onSpotsStatus?.({ scope: 'band', modes, budget: typeof b === 'number' && Number.isFinite(b) ? b : null });
      return;
    }
    // ★★ beta92 THE BAND SKIMMER's CW / RTTY rows, windows and marks (src/services/bandSkim.ts — checked there)
    if (msg.type === 'band_skim' && msg.data) {
      if (!this.spotsOn) return;
      const sk = parseBandSkim(msg.data);
      if (sk) this.cb.onBandSkim?.(sk);
    }
  }

  private _handleBinary(buf: ArrayBuffer) {
    if (buf.byteLength < 1) return;
    const dv = new DataView(buf);
    const op = dv.getUint8(0);
    // ★★ beta98 the constellation card's frame — whatever decoder runs (only sent to a socket that asked)
    if (op === CONSTELLATION_OP) { if (this.constOn) this.cb.onConstellation?.(buf); return; }

    // Frames are only meaningful against the attached decoder — 0x01 means
    // "text" for FSK, "greyscale line" for WEFAX and "RGB line" for SSTV.
    switch (this.mode) {
      case 'rtty':
      case 'navtex':
      // ★ Same text framing: a decoded minute, and the state/carrier lines that say what the
      //   decoder is doing WHILE it waits — a panel silent for a minute looks broken.
      case 'time':
      // ★ CW: the primary signal's text, as RTTY's; the skimmer sends no text frame, only its state (and JSON lists).
      case 'cw':
      case 'cwskim':
      // ★ PSK: the same — the primary signal's text, the state, and JSON lists.
      case 'psk':
      case 'pskskim':
      // ★ the RTTY skimmer: the state only (its rows are JSON)
      case 'rttyskim':
      // ★ DSC: a call's line (the box draws from the JSON instead) and the state.
      case 'dsc':
      // ★ SITOR-A: the link's text (both stations, labelled) and its state; the status line comes as JSON.
      case 'sitora':
      // ★ EAS / SAME and SELCAL: one line per alert / call and the state (0 listening, 1 reading) — src/services/alertDecoders.ts.
      case 'same':
      case 'selcal':
      // ★ V12 2G HF ALE: one line a transmission and the state (0 listening, 1 reading); ale_status comes as JSON.
      case 'ale':
      // ★★★ b104 PAGE: one line per page and the state (0 hunting, 1 locked); paging_status comes as JSON.
      case 'paging':
      // ★ V12 HFDL: one line per message (hfdl_status comes as JSON)
      case 'hfdl':
      // ★ MFSK / OLIVIA / THOR: the text as it decodes and the state (0 searching, 1 locked); textmode_status comes as JSON.
      case 'mfsk':
      // ★ JTTY: a finished message's line (the box draws its rows from the JSON) and the state.
      case 'jtty':
      // ★ V12 NCDXF beacons: a line per beacon heard and the state (0 off a beacon frequency, 3 tracking).
      case 'ncdxf':
      // ★ V12 balloons: a line per report, the state, and 0x0B — an SSDV picture so far (balloonPicture reads it)
      case 'balloon':
      // ★ V12 DTMF + 5-tone: a line per string / call (what may be shown is the server's decision) and the state.
      case 'tones':
      // ★ V12 VOR / ILS and 406 MHz beacons: their lines (what may be shown is the server's decision) and the state.
      case 'vor':
      case 'sarsat':
      // ★ SATELLITE-BEST 1.2: AO-73's telemetry — a line per frame and the state (its values come as fctlm_status JSON)
      case 'fctlm':
        if (op === 0x0b && this.mode === 'balloon') { this.cb.onBalloonPicture?.(buf); return; }
        if (op === 0x01 && buf.byteLength >= 13) {
          const len = dv.getUint32(9, false);           // big-endian
          const text = new TextDecoder().decode(new Uint8Array(buf, 13, Math.min(len, buf.byteLength - 13)));
          if (text) this.cb.onText?.(text);
        } else if (op === 0x03 && buf.byteLength >= 2) {
          this.cb.onState?.(dv.getUint8(1));
        } else if (op === 0x06 && buf.byteLength >= 3 && this.mode === 'rtty') {
          this.cb.onTuneHint?.(dv.getInt16(1, false));
        } else if (op === RTTY_TONES_OP && this.mode === 'rtty') {
          const t = parseRttyTones(new Uint8Array(buf));
          if (t) this.cb.onRttyTones?.(t);
        } else if (op === 0x07 && buf.byteLength >= 13 && this.mode === 'navtex') {
          this.cb.onNavtexFec?.({ clean: dv.getUint32(1, false), repaired: dv.getUint32(5, false), lost: dv.getUint32(9, false),
                                  ...(buf.byteLength >= 21 ? { agreed: dv.getUint32(13, false), disagreed: dv.getUint32(17, false) } : {}) });
        } else if (op === 0x08 && buf.byteLength >= 5 && this.mode === 'navtex') {
          this.cb.onNavtexSlice?.(dv.getInt16(1, false) / 10, dv.getInt16(3, false) / 10);
        }
        return;

      case 'wefax':
        if (op === 0x01 && buf.byteLength >= 9) {
          const line = dv.getUint32(1, false);
          const width = dv.getUint32(5, false);
          const px = new Uint8Array(buf, 9, Math.min(width, buf.byteLength - 9));
          this.cb.onImageLine?.(line, width, px, false);
        } else if (op === 0x02) {
          this.cb.onImageStart?.(0, 0);                 // width arrives with the first line
        } else if (op === 0x03) {
          this.cb.onImageDone?.();
        } else if (op === 0x04 && buf.byteLength >= 2) {
          this.cb.onWefaxPhase?.(dv.getUint8(1));
        } else if (op === 0x08) {
          // ★ The decoder's own account of a phasing decision (2026-10-07) — for whoever opens the console.
          console.info('[wefax]', new TextDecoder().decode(new Uint8Array(buf, 1)));
        }
        return;

      // ★ FELD HELL: WEFAX's grey line, re-sent as the strip fills (a line simply replaces itself), and 0x02 a new picture.
      case 'hell':
        if (op === 0x01 && buf.byteLength >= 9) {
          const line = dv.getUint32(1, false);
          const width = dv.getUint32(5, false);
          this.cb.onImageLine?.(line, width, new Uint8Array(buf, 9, Math.min(width, buf.byteLength - 9)), false);
        } else if (op === 0x02) {
          this.cb.onImageStart?.(0, 0);
        }
        return;

      // ★ V12 METEOR LRPT: the preview arrives in SSTV's frames (0x07 start · 0x01 RGB line · 0x02 name · 0x05 complete)
      case 'lrpt':
      case 'sstv':
        switch (op) {
          case 0x07:
            if (buf.byteLength >= 9) {
              this.cb.onImageStart?.(dv.getUint32(1, false), dv.getUint32(5, false));
            }
            return;
          case 0x01:
            if (buf.byteLength >= 9) {
              const y = dv.getUint32(1, false);
              const w = dv.getUint32(5, false);
              const px = new Uint8Array(buf, 9, Math.min(w * 3, buf.byteLength - 9));
              this.cb.onImageLine?.(y, w, px, true);
            }
            return;
          case 0x02:
            if (buf.byteLength >= 3) {
              const len = dv.getUint16(1, false);
              this.cb.onSstvMode?.(
                new TextDecoder().decode(new Uint8Array(buf, 3, Math.min(len, buf.byteLength - 3))));
            }
            return;
          case 0x03:
            if (buf.byteLength >= 4) {
              const len = dv.getUint16(2, false);        // note the 0x00 pad byte at [1]
              this.cb.onStatus?.(
                new TextDecoder().decode(new Uint8Array(buf, 4, Math.min(len, buf.byteLength - 4))));
            }
            return;
          case 0x05:
            this.cb.onImageDone?.();
            return;
          case 0x09:
            // ★★★ beta96 LRPT only: the row's other channels (lrptChannels.ts parses and bounds it)
            if (this.mode === 'lrpt') this.cb.onLrptChanRow?.(new Uint8Array(buf));
            return;
          case 0x08:
            // ★★ A REDRAW IS NOT A NEW PICTURE (audit 2026-10-04, decoders.ts:303 / main.ts:11514). This
            //    called onImageStart, so the web client banked the UNCORRECTED copy as PREV (the
            //    picture had just completed) and drew the corrected one on a fresh 600-line canvas —
            //    every slant-corrected SSTV picture left its own crooked twin behind as PREV. The app
            //    (DecoderClient.ts) ignores 0x08 and lets the repainted lines land in place; so now
            //    does this, through onImageRedraw.
            this.cb.onImageRedraw?.();
            return;
          default:
            return;                                      // 0x04 sync — nothing to show
        }

      default:
        return;   // nothing attached; spots arrive as text, not here
    }
  }
}
