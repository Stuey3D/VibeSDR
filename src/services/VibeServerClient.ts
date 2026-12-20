// VibeServerClient.ts — VibeServer, and the home for everything it is about to grow.
//
// ★★★ WHY THIS EXISTS AT ALL. VibeServer's protocol was derived from UberSDR's — the website puts
//     it as VibeDSP + UberSDR = VibeServer — so for a year one class served both, told apart by a
//     mutable `isVibeServer` flag. The flag could only become true when a MESSAGE arrived, so
//     everything decided at connect time was decided as UberSDR and patched afterwards, and the
//     two products broke each other in both directions for a year. Stuart, 2026-09-08: "everytime
//     we seem to make changes to VibeServer it causes issues on UberSDR and Vice Versa".
//
// ★★★ AND IT IS A PRECONDITION, NOT A TIDY-UP. VibeServer is getting DAB (already in the web
//     client and the server), then ADS-B, AIS, ACARS and DRM. UberSDR has none of those. Every one
//     of them would have been another branch on that flag, in a file UberSDR also has to run.
//     They belong here, where UberSDR cannot see them and cannot be broken by them.
//
// ★★ WHAT IS *NOT* HERE, DELIBERATELY: everything both servers speak. That is SdrWsClient, one
//    copy, so a fix to the shared half still reaches both — which is the good half of the old
//    arrangement and worth keeping. Only the divergence is below.
import { AdsbDeltaStore } from './adsbDelta';   // ★★ V12 beta96 ADS-B as deltas
import { VibeServerWsClient, LADDERS_FOR } from './VibeServerWsClient';
import { parseDabMessage, dabSafeText } from './dabTypes';
import { holdNativeHealing } from '../components/AudioPlayer';
import { DabExitGuard } from './dabStepper';
import { DabWideJoin } from './dabWideJoin';
import { DabAssembler } from './dabAssemble';
import { parseAdsbMessage } from './adsbTypes';
import { AdsbInfoStore } from './adsbInfo';
import { ismSanitise } from './ism';
import { ndbSanitise, parseNdbFound, parseNdbStats } from './ndb';
import { drmSanitise, drmIqSanitise } from './drm';   // ★ V12 DRM
import { parseAmSync } from './amSync';   // ★ V12 synchronous AM
import { parseFreeDv, freedvSubMessage, type FreeDvChoice, type FreeDvSideband } from './freedv';   // ★ V12 FreeDV digital voice
import { parseM17, m17StatusMessage } from './m17';   // ★ V12 M17 digital voice
import { parseDvsig, dvsigStatusMessage, dvsigPinMessage, type DvPin } from './dvsig';   // ★ V12 DV ID
import { parseBwAuto } from './bwAuto';   // ★★ V12 the AUTO key by the passband sliders
import { aisSanitise, aisTrailSanitise } from './tracks';   // ★ V12 AIS
import { parseAvReport } from './aviation';   // ★ V12 Aircraft datalink
import { parseSondeReport } from './sondes';   // ★ V12 radiosondes (RS41)
import { vorMapSanitise } from './vorMap';     // ★ V12 the VOR / ILS map
import { parseSatPlaceReply, satPlaceMsg } from './satPlace';   // ★★ b101 VibeServer Simple
import { parseSatList, parseSatPicked, parseSatReadout, parseSatTrack, parseSatVfoB, satPickMsg, satDopplerMsg, satVfoBMsg, SAT_DROP_MSG, SAT_VFOB_OFF_MSG } from './satellites';   // ★ V12 satellites
import { parseSatHybrid, parseSatSingle } from './satSingle';   // ★★★ beta96 single mode: satellites
import { parseDecShared } from './sharedDecoders';   // ★★★ the room's decoder on a shared dial (2026-11-24)
import { parseDabScan, parseFmScan } from './dabBandScan';
import { othersEnded, type WholeKind } from './wholeModeResume';   // ★ V12: coming back to a whole-radio mode

export {
  MODE_BANDWIDTHS,
  type SDRMode,
  type SDRStatus,
  type IdlePolicy,
  type RdsExt,
  type RadioCaps,
  type SDRCallbacks,
} from './sdrProtocol';

export class VibeServerClient extends VibeServerWsClient {
  /** ★ How many spectrum bins to ask for. A VibeServer honours the request — that is what makes
   *  one waterfall serve tens of listeners at a quarter of the bandwidth. UberSDR ignores it. */
  static readonly BINS = VibeServerWsClient.VIBE_BINS;
  protected binsSuffix(): string { return `&bins=${VibeServerClient.BINS}`; }

  /** VibeServer's rungs. Its full rate is 20 fps, not UberSDR's 10 — asking a 20 fps server for
   *  10 and reading the difference as a failing link is exactly what the old late-flipping flag
   *  caused ("is auto link management set to UberSDR standards?"). */
  protected ladderFor(): number[] { return LADDERS_FOR.vibeserver; }

  /** ★★★ ONE LEVER, AND IT IS NOT A DIVISOR. VibeServer takes an absolute fftRate. The divisor
   *  compounds with whatever rung the controller already chose — ÷3 of the 3.3 floor is 1 fps —
   *  so the worse the link, the harder it was hit. A VibeServer must never be sent set_rate, and
   *  now it cannot be: this class does not implement it. */
  protected sendRateLever(): void { /* no divisor lever on a VibeServer — see sendPowersaveLever */ }

  protected sendPowersaveLever(targetFps: number): void {
    if (this.spectrumWs?.readyState !== WebSocket.OPEN || targetFps <= 0) return;
    this.rateDivisor = 1;                       // one lever only
    this.spectrumWs.send(JSON.stringify({ type: 'fftRate', value: targetFps }));
  }

  // ─── DAB ────────────────────────────────────────────────────────────────────────────────────
  //
  // ★★★ THIS IS WHY THE SPLIT HAD TO HAPPEN FIRST. UberSDR has no DAB, and every line below would
  //     otherwise have been another branch on the old mutable flag, in a file UberSDR also runs.
  //     ADS-B, AIS, ACARS and DRM land here next, for the same reason.

  /** Enter or leave DAB, optionally naming the multiplex (channel index) and service.
   *
   *  ★ THE SERVER OWNS THE DIAL IN DAB. It sets the radio to the block centre and the DAB sample
   *    rate itself; the client never tunes, because there is no VFO inside a multiplex. Setting
   *    `dabHeld` is what locks tune/zoom/pan/resetView out — see SdrWsClient.dabHeld, which is the
   *    single reader every one of those paths passes through.
   *
   *  ★★ THE HOLD IS SET BEFORE THE SEND AND CLEARED BEFORE THE SEND. A `dab off` that raced its
   *     own reply used to leave the view locked until the next connect; the lock is a client-side
   *     rule about what the user may ask for, so it belongs to the REQUEST, not to the answer. */
  /* ★★★ EVERY DAB TRANSITION HOLDS THE NATIVE SELF-HEAL — HERE, NOT AT THE CALL SITES. Entering,
   *     leaving and changing a multiplex, and picking a service, are seconds of frames arriving
   *     with nothing to play (acquisition + priming), which the heal judged a stall and "repaired"
   *     mid-lock (Stuart, 2026-09-29: "DAB worked previously to the new audio watchdog"). Every
   *     sender — the DAB button, the block drum, a DAB bookmark, a mode pick that leaves DAB, the
   *     wrist — ends in dab()/dabService(), so holding here holds for all of them (ONE RULE, ONE
   *     READER). 15 s for a multiplex change: a 32-bit server can take that long to lock. 6 s for
   *     a service inside the tuned multiplex. */
  static readonly DAB_MUX_HOLD_MS = 15_000;
  static readonly DAB_SERVICE_HOLD_MS = 6_000;
  /** The last multiplex / service the SERVER reported — a change we did not ask for (the owner's
   *  landing after a connect, another listener on the shared dial) is the same pause. */
  private dabSeenChannel: string | null = null;
  private dabSeenSid: number | null = null;

  /** ★★★ Reports that arrive after our own `dab off` are ghosts — see DabExitGuard (dabStepper.ts). */
  private dabExit = new DabExitGuard();
  private dabOwnOn = false;   // ★★ V12 own station — the last report's own.on (docs/v12/DAB-OWN-STATION.md)

  dab(on: boolean, channel?: number, sid?: number) {
    if (this.askBlocked()) return;   // ★★ ask before tuning — the multiplex is everybody's on a shared dial
    holdNativeHealing(VibeServerClient.DAB_MUX_HOLD_MS,
      on ? `DAB on${channel !== undefined ? ' block #' + channel : ''}` : 'DAB off');
    if (!on) { this.dabSeenChannel = null; this.dabSeenSid = null; }
    if (on) this.dabExit.entered(); else this.dabExit.left(Date.now());
    if (on) this.cancelPacedTune();   // ★ a held tune must not land on top of the multiplex (tunePace.ts)
    this.dabHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    const m: Record<string, unknown> = { type: 'dab', on: on ? 1 : 0 };
    if (channel !== undefined) m.channel = channel;
    if (sid     !== undefined) m.sid     = sid;
    this.sendSpectrum(m);
  }

  private dabWideJoin = new DabWideJoin();
  private dabAsm = new DabAssembler();
  /** ★ The Signal pane is open (dab=2): the constellation + impulse response come with each report only while it is.
   *  Remembered, so a reconnect restates it. */
  private dabScopesOn = false;
  private dabScopesSaidAt = 0;
  dabScopes(on: boolean) {
    this.dabScopesOn = on;
    this.dabScopesSaidAt = Date.now();
    this.sendSpectrum({ type: 'dab_scopes', on: on ? 1 : 0 });
  }
  /** ★★ V12 FreeDV: AUTO or one sub-mode by hand (the fallback when AUTO cannot settle); null only asks for the current
   *  report (entering the mode, a reconnect). On a shared dial the choice is the room's, so it asks before tuning
   *  (dialChat ASK_SHARED_SETTINGS has "freedv_sub", as the server's list does). */
  /** ★★ V12 M17: ask for the receiver's current report (entering the mode, a reconnect, a room already in M17). Nothing
   *  to choose inside the mode, so nothing to gate. */
  m17Status() { this.sendSpectrum(m17StatusMessage()); }
  /** ★★ V12 DV ID: the report (read-only), or AUTO / one system pinned (on a shared dial the room's, as FreeDV's sub-mode). */
  dvsigStatus() { this.sendSpectrum(dvsigStatusMessage()); }
  dvsigPin(pin: DvPin) { this.sendSpectrum(dvsigPinMessage(pin)); }
  /** ★ …and `sb`, the sideband: AUTO (FreeDV's convention, LSB below 10 MHz) or USB / LSB by hand (Stuart 2026-11-16). */
  freedvSub(sub: FreeDvChoice | null, sb?: FreeDvSideband | null) {
    if ((sub || sb) && this.askBlocked()) return;
    if (sb) this.fdvSbSel = sb;
    this.sendSpectrum(freedvSubMessage(sub, sb));
  }

  /** ★★ V12 THE DRM CONSTELLATION (2026-11-12): the DRM Signal pane is open — the server sends {"type":"drm_iq"} only then
   *  (and copies no cells while nobody looks). Remembered, so a reconnect restates it (the self-healing check in 'drm'). */
  private drmScopesOn = false;
  private drmScopesSaidAt = 0;
  private drmIqAt = 0;
  /** ★★ V12 (Stuart 12-03): this listener hears an out-of-spec PS station RAW rather than CORRECTED (the default) — their own
   *  audio only. Said on a press, on the first report that carries psFix, and restated while RAW (a reconnect). */
  private drmPsRawOn = false;
  private drmPsSaidAt = 0;
  setDrmPsRaw(raw: boolean) {
    this.drmPsRawOn = raw;
    this.drmPsSaidAt = Date.now();
    this.sendSpectrum({ type: 'drm_ps', raw: raw ? 1 : 0 });
  }
  /** The remembered choice at start-up — said to the server on the first report that needs it. */
  initDrmPsRaw(raw: boolean) { this.drmPsRawOn = raw; }
  /** ★★ 12-16 play this DRM programme (a short id; −1 = the first). On a shared dial it is the room's (gated). */
  setDrmService(i: number) { this.sendSpectrum({ type: 'drm_svc', i }); }
  drmScopes(on: boolean) {
    if (on === this.drmScopesOn) return;
    this.drmScopesOn = on;
    this.drmScopesSaidAt = Date.now();
    this.sendSpectrum({ type: 'drm_scopes', on: on ? 1 : 0 });
  }

  /** Switch service WITHIN the tuned multiplex — no retune, no re-acquire. */
  dabService(sid: number) {
    /* ★★ ask before tuning — the station is everybody's on a shared dial; ★★ V12 OWN STATION: unless the server says a pick
     *  is this listener's alone (own.on, docs/v12/DAB-OWN-STATION.md) — then it changes nobody else's audio. */
    if (!this.dabOwnOn && this.askBlocked()) return;
    holdNativeHealing(VibeServerClient.DAB_SERVICE_HOLD_MS, `DAB service ${sid}`);
    this.sendSpectrum({ type: 'dab_service', sid });
  }

  /** ★★ V12: start / stop a DAB band scan. The server decides who may (a single-user radio, or the admin) and answers in
   *  words; a tune while it runs ends it there (the server leaves the dial to the person tuning). */
  dabScan(on: boolean) { this.sendSpectrum({ type: 'dab_scan', on: on ? 1 : 0 }); }
  /** ★★ V12: the last scan's list (a `dab_scan` back) — read-only, anyone; an older server ignores the type. */
  dabScanGet() { this.sendSpectrum({ type: 'dab_scan_get' }); }

  // ─── ADS-B (V12, docs/v12/ADSB.md) ───────────────────────────────────────────────────────────
  //
  // ★★★ THE SAME SHAPE AS DAB, ON PURPOSE. The server takes the whole radio to 1090 MHz, decodes on
  //     its own thread and reports once a second; the client never tunes, so `adsbHeld` locks
  //     tune/zoom/pan/resetView through the same single reader dabHeld uses (SdrWsClient). The hold
  //     is set and cleared with the REQUEST, for the reason dab() gives.
  // ★★ DAB ↔ ADS-B IS THE SERVER'S JOB: entering one leaves the other through its own door, and
  //    every listener hears `dab_off` / `adsb_off` first. Nothing here second-guesses that.

  /** ★★★ Reports that arrive after our own `adsb off` are ghosts — the DabExitGuard rule, unchanged
   *  (a report already on the wire re-opened the box over the receiver we had just been given back). */
  private adsbExit = new DabExitGuard();
  /** ★★ V12 beta96 the ADS-B table as the delta listener holds it (adsbDelta.ts). */
  private adsbDelta = new AdsbDeltaStore();
  /** ★ What each aircraft is (adsb_info), per hex, merged into every report — adsbInfo.ts. */
  private adsbInfo = new AdsbInfoStore();
  /** Date.now() of the last report — see adsbSilentMs. */
  private adsbLastAt = 0;
  /** ★ When the self-heal was last held for ADS-B — see the `adsb` case. */
  private adsbHealHeldAt = 0;
  static readonly ADSB_ENTER_HOLD_MS = 15_000;
  static readonly ADSB_QUIET_HOLD_MS = 6_000;

  adsb(on: boolean) {
    if (this.askBlocked()) return;   // ★★ ask before tuning — it takes everybody's radio to 1090
    /* ★★★ THERE IS NO AUDIO IN ADS-B (the server runs the receiver spectrum-only), and the native
     *  self-heal reads a stream with no audio as a stall to repair. Held here for the entry, and
     *  kept held by the reports while the mode runs (see the `adsb` case). */
    holdNativeHealing(VibeServerClient.ADSB_ENTER_HOLD_MS, on ? 'ADS-B on' : 'ADS-B off');
    if (on) { this.adsbExit.entered(); this.cancelPacedTune(); }
    else this.adsbExit.left(Date.now());
    this.adsbHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    if (on) this.adsbLastAt = Date.now();   // ★ the silence clock starts at the ask, not at 1970
    if (on) this.wholeAskAt.adsb = Date.now();
    this.sendSpectrum({ type: 'adsb', on: on ? 1 : 0 });
  }

  /** ★ How long since the last report while we believe the receiver is in ADS-B (0 when it is not).
   *  A receiver that LEFT ADS-B while we were away (the last listener's socket closed and the
   *  server gave the radio back, telling nobody) would otherwise leave the dial locked here for
   *  ever — so the screen asks, and a long silence lets the hold go (adsbForget). */
  adsbSilentMs(now = Date.now()): number { return this.adsbHeld ? now - this.adsbLastAt : 0; }
  /** Drop the hold WITHOUT telling the server — it is not in ADS-B; we were merely told nothing. */
  adsbForget() { this.adsbHeld = false; }

  /* ── ★★★ COMING BACK TO A WHOLE-RADIO MODE (wholeModeResume.ts — Stuart, 2026-10-27: the ADS-B / NDB map "dropped back
   *  to a waterfall view on the previous frequency" after a switch to another app). ── */
  /** Date.now() of the last report of each whole-radio mode — what the screen's lapsed-hold check reads (holdLapsed). */
  private wholeLastAt: Record<WholeKind, number> = { adsb: 0, ndb: 0, ism: 0, ais: 0 };
  wholeReportAt(kind: WholeKind): number { return kind === 'adsb' ? this.adsbLastAt : this.wholeLastAt[kind]; }
  /** ★★ ASK for a whole-radio mode back after the server left it while we were away. A QUESTION, not an entry: the server
   *  grants it only if nobody else is on the radio and nobody has tuned it since (shim modeResume), and answers
   *  `mode_resume` either way. @return false if it could not be asked (no socket, or the dial is somebody else's). */
  modeResume(kind: WholeKind): boolean {
    if (this.askBlocked()) return false;   // ★★ ask before tuning — it would move everybody's radio
    return this.sendSpectrum({ type: 'mode_resume', mode: kind });
  }
  /** ★ Date.now() of OUR OWN last entry of each whole-radio mode — othersEnded's grace for the mode we came from. */
  private wholeAskAt: Record<WholeKind, number> = { adsb: 0, ndb: 0, ism: 0, ais: 0 };
  /** ★★★ A report of `kind` means the server is in `kind` — and, one whole-radio mode at a time, in none of the others
   *  (wholeModeResume.othersEnded: back past the hold to the server's idle ADS-B, the ISM screen stayed over 1090 MHz).
   *  Each is let go exactly as its own `_off` does, so the screen's own handlers close it. */
  private wholeOthersOff(kind: WholeKind) {
    const held: Record<WholeKind, boolean> = { adsb: this.adsbHeld, ndb: this.ndbHeld, ism: this.ismHeld, ais: this.aisHeld };
    for (const k of othersEnded(kind, held, this.wholeAskAt, Date.now())) {
      if (k === 'adsb') { this.adsbHeld = false; this.adsbInfo.clear(); this.callbacks.onAdsb?.(null); }
      else if (k === 'ndb') { this.ndbHeld = false; this.callbacks.onNdb?.(null); }
      else if (k === 'ism') { this.ismHeld = false; this.callbacks.onIsm?.(null); }
      else { this.aisHeld = false; this.callbacks.onAis?.(null); }
    }
  }
  /** Drop a whole-radio hold WITHOUT telling the server (adsbForget's rule) — it has left the mode; nobody told us. */
  wholeForget(kind: WholeKind) {
    if (kind === 'adsb') this.adsbHeld = false;
    else if (kind === 'ndb') this.ndbHeld = false;
    else if (kind === 'ism') this.ismHeld = false;
    else this.aisHeld = false;
  }

  /* ── ISM (V12, docs/v12/ISM-DECODER.md) — ADS-B's pattern: a mode entered and left by name, the server owns the band
   *  (the shared-dial contract: a press sends a step, the next report says where the radio is). ── */
  /** ★ Reports after our own `ism off` are ghosts (DabExitGuard, as for DAB and ADS-B). */
  private ismExit = new DabExitGuard();
  private ismHealHeldAt = 0;
  static readonly ISM_HOLD_MS = 8_000;

  ism(on: boolean, o: { band?: string; step?: number; hz?: number } = {}) {
    if (this.askBlocked()) return;   // ★★ ask before tuning — it takes everybody's radio to the band
    /* ★★ No audio on a band (the server sends none in ISM, as in ADS-B): the native self-heal would read the silence as a
     *  stall. Held for the entry and a step, and by the reports while the mode runs. */
    holdNativeHealing(VibeServerClient.ISM_HOLD_MS, on ? 'ISM on' : 'ISM off');
    if (on) { this.ismExit.entered(); this.cancelPacedTune(); }
    else this.ismExit.left(Date.now());
    this.ismHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    if (on) this.wholeLastAt.ism = Date.now();   // ★ the silence clock starts at the ask (wholeModeResume.holdLapsed)
    if (on) this.wholeAskAt.ism = Date.now();
    const m: Record<string, unknown> = { type: 'ism', on: on ? 1 : 0 };
    if (on && o.band) m.band = o.band;
    if (on && o.step) m.step = o.step > 0 ? 1 : -1;
    if (on && o.hz && o.hz > 0) m.hz = Math.round(o.hz);
    this.sendSpectrum(m);
  }

  /* ── NDB (V12, docs/v12/NDB-SKIMMER.md) — ADS-B's pattern: a whole-radio mode entered and left by name; the server puts
   *  the capture on the LF beacon band, skims every carrier and sends a report a second. No audio (spectrum-only). ── */
  /** ★ Reports after our own `ndb off` are ghosts (DabExitGuard, as for DAB, ADS-B and ISM). */
  private ndbExit = new DabExitGuard();
  private ndbHealHeldAt = 0;
  static readonly NDB_HOLD_MS = 8_000;

  ndb(on: boolean) {
    if (this.askBlocked()) return;   // ★★ ask before tuning — it takes everybody's radio to the beacon band
    holdNativeHealing(VibeServerClient.NDB_HOLD_MS, on ? 'NDB on' : 'NDB off');
    if (on) { this.ndbExit.entered(); this.cancelPacedTune(); }
    else this.ndbExit.left(Date.now());
    this.ndbHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    if (on) this.wholeLastAt.ndb = Date.now();   // ★ the silence clock starts at the ask (wholeModeResume.holdLapsed)
    if (on) this.wholeAskAt.ndb = Date.now();
    this.sendSpectrum({ type: 'ndb', on: on ? 1 : 0 });
  }
  /** Find NDB — published beacons nearest the receiver first (in or out of the mode); answered by `ndb_found`. */
  ndbFind(q: string, limit = 60) { this.sendSpectrum({ type: 'ndb_find', q: String(q).slice(0, 40), limit }); }
  /** The reception stats (in memory on the server, 7 days); answered by `ndb_stats`. */
  ndbStats() { this.sendSpectrum({ type: 'ndb_stats' }); }
  /** ★★ V12 2026-11-04: the OWNER's decision on a "Suspected …" beacon (owner-only on the server: adminGate) — confirm makes it
   *  an Exact match on this server, reject stops that airfield being suggested for ident@frequency, forget undoes either. */
  ndbConfirm(act: 'confirm' | 'reject' | 'forget', ident: string, hz: number, airfield: string) {
    this.sendSpectrum({ type: 'ndb_confirm', act, ident: String(ident).slice(0, 6), hz: Math.round(hz), airfield: String(airfield).slice(0, 4) });
  }
  /* ── V12 AIS (docs/v12/AIS-APRS.md) — ADS-B's pattern: a whole-radio mode entered and left by name; the server puts the
   *  radio on 162.000 MHz, decodes both channels and ignores tune / zoom / mode while it runs. No audio is sent. ── */
  /** ★ Reports after our own `ais off` are ghosts (DabExitGuard, as for DAB, ADS-B and ISM). */
  private aisExit = new DabExitGuard();
  private aisHealHeldAt = 0;
  static readonly AIS_HOLD_MS = 8_000;

  ais(on: boolean, band?: string) {
    if (this.askBlocked()) return;   // ★★ ask before tuning — it takes everybody's radio to 162 MHz
    holdNativeHealing(VibeServerClient.AIS_HOLD_MS, on ? 'AIS on' : 'AIS off');
    if (on) { this.aisExit.entered(); this.cancelPacedTune(); }
    else this.aisExit.left(Date.now());
    this.aisHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    if (on) this.wholeLastAt.ais = Date.now();   // ★ the silence clock starts at the ask (wholeModeResume.holdLapsed)
    if (on) this.wholeAskAt.ais = Date.now();
    this.sendSpectrum(on && band ? { type: 'ais', on: 1, band } : { type: 'ais', on: on ? 1 : 0 });   // ★★★ beta96 'ais+dsc' 
  }
  /* ── V12 AIRCRAFT DATALINK (docs/v12/AVIATION.md) — AIS's pattern with ISM's bands: the server puts the radio on the
   *  band (ACARS 131.675 / VDL2 136.8625 MHz), decodes every channel, ignores tune / zoom / mode while it runs. ── */
  private avExit = new DabExitGuard();
  avdataHeld = false;
  /** `band`: 'acars' | 'vdl2' (the server's avdataBands ids); omitted = where it last was, else its first band. */
  avdata(on: boolean, band?: string) {
    if (this.askBlocked()) return;   // ★★ ask before tuning — it takes everybody's radio to the airband
    holdNativeHealing(VibeServerClient.AIS_HOLD_MS, on ? 'datalink on' : 'datalink off');
    if (on && !this.avdataHeld) { this.avExit.entered(); this.cancelPacedTune(); }
    else if (!on) this.avExit.left(Date.now());
    this.avdataHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    this.sendSpectrum(on && band ? { type: 'avdata', on: 1, band } : { type: 'avdata', on: on ? 1 : 0 });
  }
  /* ── V12 RADIOSONDES (docs/v12/RS41.md) — the datalink's pattern: the server puts the radio on a 400–406 MHz band,
   *  finds and decodes every RS41 in the capture, ignores tune / zoom / mode while it runs. ── */
  private sdExit = new DabExitGuard();
  sondesHeld = false;
  /** `band`: 'lo' | 'mid' | 'hi' | 'all' (the server's sondesBands ids); omitted = where it last was, else its default. */
  sondes(on: boolean, band?: string) {
    if (this.askBlocked()) return;   // ★★ ask before tuning — it takes everybody's radio to 400 MHz
    holdNativeHealing(VibeServerClient.AIS_HOLD_MS, on ? 'sondes on' : 'sondes off');
    if (on && !this.sondesHeld) { this.sdExit.entered(); this.cancelPacedTune(); }
    else if (!on) this.sdExit.left(Date.now());
    this.sondesHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    this.sendSpectrum(on && band ? { type: 'sondes', on: 1, band } : { type: 'sondes', on: on ? 1 : 0 });
  }
  /* ── V12 THE VOR / ILS MAP (docs/v12/VOR-MAP.md) — NDB's rules, the sondes' pattern: the server sweeps 108–118 MHz window
   *  by window, decodes every channel, ignores tune / zoom / mode while it runs. ── */
  private vmExit = new DabExitGuard();
  vormap(on: boolean) {
    if (this.askBlocked()) return;   // ★★ ask before tuning — it takes everybody's radio across the navaid band
    holdNativeHealing(VibeServerClient.AIS_HOLD_MS, on ? 'VOR map on' : 'VOR map off');
    if (on && !this.vormapHeld) { this.vmExit.entered(); this.cancelPacedTune(); }
    else if (!on) this.vmExit.left(Date.now());
    this.vormapHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    this.sendSpectrum({ type: 'vormap', on: on ? 1 : 0 });
  }
  /* ── V12 SATELLITES (docs/v12/SATELLITE-ENGINE.md): the picker's question is free (it changes nothing); the Doppler lock
   *  moves the dial on a shared receiver, so it asks before tuning like a tune. The server owns the lock (the dial it
   *  snaps to arrives in the config, the readout as {"type":"sat"}). ── */
  satList() { this.sendSpectrum({ type: 'sat_list' }); }
  satTrack(norad: number, aos: number, los: number) { this.sendSpectrum({ type: 'sat_list', op: 'track', norad, aos, los }); }
  satLock(on: boolean, norad?: number) {
    if (this.askBlocked()) return;
    this.sendSpectrum(on ? (norad ? { type: 'sat', op: 'lock', norad } : { type: 'sat', op: 'lock' }) : { type: 'sat', op: 'unlock' });
  }
  /* ★★★ SATELLITE MODE (docs/v12/SATELLITE-MODE.md THE CONTRACT): a pick tunes, locks and attaches the decoder in one step on
   *  the server, so it asks before tuning like a tune (false = held by the gate); the Doppler key and the drop do not move
   *  the dial by themselves, and the drop is always sent — a lock must never outlive the mode. */
  satPick(norad: number, tx: number, doppler: boolean): boolean {
    if (this.askBlocked()) return false;
    this.serverTakesDial();   // ★ the pick tunes on the server — its dial must be adopted (serverTakesDial)
    this.sendSpectrum(satPickMsg(norad, tx, doppler)); return true;
  }
  satDoppler(on: boolean) { this.sendSpectrum(satDopplerMsg(on)); }
  /** ★★ b101 VIBESERVER SIMPLE: this listener's position for the server's satellite engine (its 4-character square's centre
   *  only — satPlace.ts), or null = CLEAR. Moves no dial. */
  satPlace(p: { lat: number; lon: number } | null) { const m = satPlaceMsg(p); if (m) this.sendSpectrum(m); }
  satDrop() { this.serverTakesDial(); this.sendSpectrum({ ...SAT_DROP_MSG }); }
  /** ★★★ beta92 OPEN IN VFO B: another downlink of the picked bird on THIS listener's VFO B (it moves nobody's dial — no
   *  ask-before-tuning; the server checks the window, the slots and VFO B's own rules). Off = VFO B's usual off. */
  satVfoB(norad: number, tx: number) { this.sendSpectrum(satVfoBMsg(norad, tx)); }
  satVfoBOff() { this.sendSpectrum({ ...SAT_VFOB_OFF_MSG }); }
  /** One ship's track (the map's card) — a read, answered to the asker only (`ais_trail`). */
  aisTrail(mmsi: number) {
    if (Number.isInteger(mmsi) && mmsi > 0) this.sendSpectrum({ type: 'ais_trail', mmsi });
  }

  /** ★ Raw IQ out for THIS session — the audio sheet's row. The server answers with `iqout`. */
  iqOut(on: boolean, rate = 48000) { this.sendSpectrum({ type: 'iqout', on: on ? 1 : 0, rate }); }

  /** ★ `dab` arrives about once a second with the whole measured state; `dab_off` ends it;
   *  `dab_error` is a refusal (the receiver has no DAB, or the owner switched it off) and is an
   *  EXPLANATION, not a protocol fault — the panel says why rather than showing a dead button. */
  protected handleServerMessage(msg: Record<string, unknown>): boolean {
    /* ★★★ THE REPORT IN PIECES (dab=2 — src/services/dabAssemble.ts). `dab_list` / `dab_dls` are only stored; a `dab`
     *  comes back whole, in the legacy shape, so everything below is unchanged — and an older server's full report
     *  passes straight through. */
    if (msg.type === 'dab_list' || msg.type === 'dab_dls') { this.dabAsm.ingest(msg, Date.now()); return true; }
    if (msg.type === 'dab') {
      const now = Date.now();
      const r = this.dabAsm.ingest(msg, now);
      if (r.resync) this.sendSpectrum({ type: 'dab_resync' });
      // ★ Self-healing scopes: a new socket (a reconnect) starts with them off; restate while the pane is open.
      if (this.dabScopesOn && msg.v === 2 && !('iq' in msg) && now - this.dabScopesSaidAt > 3000) {
        this.dabScopesSaidAt = now;
        this.sendSpectrum({ type: 'dab_scopes', on: 1 });
      }
      if (r.report) msg = r.report as Record<string, unknown>;
    }
    if (msg.type === 'dab_off') this.dabAsm.reset();
    /* ★★ V12 beta96 ADS-B AS DELTAS (adsbd=1 — src/services/adsbDelta.ts, shared with the web client): the table is kept
     *  here and comes back as an ordinary `adsb` message, so everything below is unchanged. Always applied, even while
     *  the exit guard drops reports, so the table never misses a tick; a gap asks for the whole table again. */
    if (msg.type === 'adsb_k' || msg.type === 'adsb_d') {
      const r = this.adsbDelta.take(msg);
      if (r.resync) this.sendSpectrum({ type: 'adsb_resync' });
      if (!r.report) return true;
      msg = r.report;
    }
    if (msg.type === 'adsb_off') this.adsbDelta.clear();
    switch (msg.type) {
      case 'dab': {
        /* ★★★ NOT A REPORT WE ASKED TO STOP. Dropped before it touches anything — dabHeld above all,
         *  which would lock the dial out on a receiver that is back on MW (DabExitGuard says why). */
        if (!this.dabExit.accept(Date.now())) return true;
        const st = parseDabMessage(msg);
        this.dabOwnOn = st.own?.on === true;
        /* ★★ A TRANSITION NOBODY HERE ASKED FOR — the server landing on DAB after a connect, or
         *    another listener moving the shared dial. Held on a CHANGE only: `dab` arrives every
         *    second, and holding on each one would switch the heal off for the whole of DAB. (Our
         *    own requests already held in dab()/dabService(); a second hold only extends it.) */
        const ch = st.channel || null;
        const sid = st.sid > 0 ? st.sid : null;
        if (!this.dabHeld) {
          holdNativeHealing(VibeServerClient.DAB_MUX_HOLD_MS, `server reports DAB${ch ? ' ' + ch : ''}`);
        } else if (ch !== null && this.dabSeenChannel !== null && ch !== this.dabSeenChannel) {
          holdNativeHealing(VibeServerClient.DAB_MUX_HOLD_MS, `server reports DAB block ${ch}`);
        } else if (sid !== null && this.dabSeenSid !== null && sid !== this.dabSeenSid) {
          holdNativeHealing(VibeServerClient.DAB_SERVICE_HOLD_MS, `server reports DAB service ${sid}`);
        }
        if (ch !== null) this.dabSeenChannel = ch;
        if (sid !== null) this.dabSeenSid = sid;
        this.dabHeld = true;
        // ★★★ 12-20 a wide range opens whole, not on the sliver a phone joined with (dabWideJoin.ts)
        if (this.dabWideJoin.ask(Date.now(), this.captureBandwidth(),
            this.getStatus().bwHz ?? 0, this.sharedDial)) this.sendSpectrum({ type: 'reset' });
        this.callbacks.onDab?.(st);
        return true;
      }
      case 'dab_off':
        this.serverTakesDial();   // ★★★ 12-14 the view that follows is the server's (someone else may have ended the mode)
        this.dabExit.offConfirmed(Date.now());
        if (this.dabHeld) holdNativeHealing(VibeServerClient.DAB_MUX_HOLD_MS, 'server reports DAB off');
        this.dabHeld = false;
        this.dabWideJoin.clear();
        this.dabSeenChannel = null; this.dabSeenSid = null;
        this.callbacks.onDab?.(null);
        return true;
      case 'adsb': {
        const now = Date.now();
        if (!this.adsbExit.accept(now)) return true;   // ★ a ghost after our own off — see adsbExit
        const r = parseAdsbMessage(msg);
        // ★ V12 aircraft data: each aircraft with what it IS (adsb_info, sent once per aircraft, kept here per hex)
        r.aircraft = this.adsbInfo.apply(r.aircraft);
        /* ★★ HOLD THE HEAL WHILE THE MODE RUNS — every few seconds, quietly (the hold extends, never
         *  shortens; logging one a second would bury the audio log). A report we did not ask for
         *  (a second listener joining a radio already in ADS-B) is the same silence. */
        if (!this.adsbHeld || now - this.adsbHealHeldAt > 3000) {
          this.adsbHealHeldAt = now;
          holdNativeHealing(VibeServerClient.ADSB_QUIET_HOLD_MS, this.adsbHeld ? 'ADS-B running' : 'server reports ADS-B',
                            this.adsbHeld);
        }
        this.wholeOthersOff('adsb');   // ★ one whole-radio mode at a time — see wholeOthersOff
        this.adsbHeld = true;
        this.adsbLastAt = now;
        this.callbacks.onAdsb?.(r);
        return true;
      }
      /* ★★ V12 aircraft data: registration, type, operator, country, route — new or changed aircraft only (full:1 =
       *  every one, to a socket that has just joined). Arrives just before the report it belongs to. */
      case 'adsb_info':
        if (!this.adsbExit.accept(Date.now())) return true;
        this.adsbInfo.take(msg);
        return true;
      case 'adsb_off':
        this.serverTakesDial();   // ★★★ 12-14 the view that follows is the server's (someone else may have ended the mode)
        this.adsbExit.offConfirmed(Date.now());
        this.adsbInfo.clear();
        this.adsbHeld = false;
        this.callbacks.onAdsb?.(null);
        return true;
      case 'adsb_error':
        this.adsbHeld = false;
        this.callbacks.onAdsb?.(null, dabSafeText(msg.why, 200) || 'ADS-B is not available on this receiver');
        return true;
      case 'ism': {
        const now = Date.now();
        if (!this.ismExit.accept(now)) return true;   // ★ a ghost after our own off
        const r = ismSanitise(msg);
        if (!r) return true;
        if (!this.ismHeld || now - this.ismHealHeldAt > 3000) {
          this.ismHealHeldAt = now;
          holdNativeHealing(VibeServerClient.ISM_HOLD_MS, this.ismHeld ? 'ISM running' : 'server reports ISM', this.ismHeld);
        }
        this.wholeOthersOff('ism');   // ★ one whole-radio mode at a time — see wholeOthersOff
        this.ismHeld = true;            // ★ arrival = the receiver is in ISM, whoever put it there
        this.wholeLastAt.ism = now;
        this.callbacks.onIsm?.(r);
        return true;
      }
      case 'ism_off':
        this.serverTakesDial();   // ★★★ 12-14 the view that follows is the server's (someone else may have ended the mode)
        this.ismExit.offConfirmed(Date.now());
        if (this.ismHeld) holdNativeHealing(VibeServerClient.ISM_HOLD_MS, 'server reports ISM off');
        this.ismHeld = false;
        this.callbacks.onIsm?.(null);
        return true;
      case 'landed':   // ★★ b98-2 the owner's landing map: this listener was landed, not joined (utils/landedMap.ts)
        this.callbacks.onLanded?.(msg);
        return true;
      case 'ism_error':
        this.ismHeld = false;
        this.callbacks.onIsm?.(null, dabSafeText(msg.why, 200) || 'ISM is not available on this receiver');
        return true;
      /* ★★ V12 NDB — the same three messages and the ghost guard; Find NDB and the stats answer the asker only. */
      case 'ndb': {
        const now = Date.now();
        if (!this.ndbExit.accept(now)) return true;   // ★ a ghost after our own off
        const r = ndbSanitise(msg);
        if (!r) return true;
        if (!this.ndbHeld || now - this.ndbHealHeldAt > 3000) {
          this.ndbHealHeldAt = now;
          holdNativeHealing(VibeServerClient.NDB_HOLD_MS, this.ndbHeld ? 'NDB running' : 'server reports NDB', this.ndbHeld);
        }
        this.wholeOthersOff('ndb');   // ★ one whole-radio mode at a time — see wholeOthersOff
        this.ndbHeld = true;            // ★ arrival = the receiver is in NDB, whoever put it there
        this.wholeLastAt.ndb = now;
        this.callbacks.onNdb?.(r);
        return true;
      }
      case 'ndb_off':
        this.serverTakesDial();   // ★★★ 12-14 the view that follows is the server's (someone else may have ended the mode)
        this.ndbExit.offConfirmed(Date.now());
        if (this.ndbHeld) holdNativeHealing(VibeServerClient.NDB_HOLD_MS, 'server reports NDB off');
        this.ndbHeld = false;
        this.callbacks.onNdb?.(null);
        return true;
      case 'ndb_error':
        this.ndbHeld = false;
        this.callbacks.onNdb?.(null, dabSafeText(msg.why, 200) || 'NDB is not available on this receiver');
        return true;
      case 'ndb_found': this.callbacks.onNdbFound?.(parseNdbFound(msg)); return true;
      case 'ndb_stats': this.callbacks.onNdbStats?.(parseNdbStats(msg)); return true;
      /* ★★ V12 DRM — the listener's own DRM receiver's report (only while their mode is DRM; a ghost after leaving is
       *  dropped by the screen, which checks the mode as the web's onDrm does). */
      case 'drm': {
        // ★ Self-healing, as DAB's scopes: a reconnected socket starts with the constellation off — restate while the pane
        //   is open and none has come for 5 s (an older server never sends one; it ignores the restatement).
        const now = Date.now();
        if (this.drmScopesOn && msg.locked === true && now - this.drmIqAt > 5000 && now - this.drmScopesSaidAt > 5000) {
          this.drmScopesSaidAt = now;
          this.sendSpectrum({ type: 'drm_scopes', on: 1 });
        }
        if ((msg.psFix === 'recentre' || msg.psFix === 'mono') && (this.drmPsRawOn || this.drmPsSaidAt === 0) && now - this.drmPsSaidAt > 20000) {
          this.drmPsSaidAt = now;   // ★ the first report says the choice either way; RAW is restated (a reconnect)
          this.sendSpectrum({ type: 'drm_ps', raw: this.drmPsRawOn ? 1 : 0 });
        }
        const d = drmSanitise(msg); if (d) this.callbacks.onDrm?.(d); return true;
      }
      // ★★ V12 the DRM constellation — only ever after drmScopes(true); checked and bounded (drmIqSanitise)
      case 'drm_iq': { const q = drmIqSanitise(msg); if (q) { this.drmIqAt = Date.now(); this.callbacks.onDrmIq?.(q); } return true; }
      /* ★ V12 CTCSS / DCS tone ID on NFM (decoders/tone_id.h): the label on change, '' = nothing locked. The server's own
       *  fixed text ("CTCSS 88.5 Hz", "DCS 023N (= 047I)"), still bounded and cleaned as any server text. */
      case 'tone': this.callbacks.onToneId?.(dabSafeText(msg.label, 40)); return true;
      /* ★ V12 the AM family's state (carrier lock + offset, the applied AUTO BW edges, AM stereo's pilot) — once a second
       *  on a change, only while the listener is in AM, SAM, ECSS or AM stereo (shim sendAmSync). */
      case 'amsync': { const a = parseAmSync(msg); if (a) this.callbacks.onAmSync?.(a); return true; }
      /* ★★ V12 FreeDV — the receiver's report when it changes (search / sync, the sub-mode heard, SNR, the station's text),
       *  and the sideband it demodulates, which the drawn passband follows. A ghost after leaving is the screen's to drop. */
      case 'freedv': {
        const f = parseFreeDv(msg);
        if (!f) return true;
        this.fdvSbSel = f.sbSel;
        this.adoptFreeDvSideband(f.sb);
        this.callbacks.onFreeDv?.(f);
        return true;
      }
      /* ★★ V12 M17 — the receiver's report when it changes (searching / in sync, the callsigns, META, packets). A ghost
       *  after leaving is the screen's to drop. */
      case 'm17': { const f = parseM17(msg); if (f) this.callbacks.onM17?.(f); return true; }
      // ★★ V12 DV ID — the receiver's report (the copy this socket may have); a ghost after leaving is the screen's to drop
      case 'dvsig': { const f = parseDvsig(msg); if (f) this.callbacks.onDvsig?.(f); return true; }
      /* ★★ V12 what AUTO has done to this listener's passband — the sliders show it while it cuts (bwAuto.ts). */
      case 'bwauto': { const b = parseBwAuto(msg); if (b) this.callbacks.onBwAuto?.(b); return true; }
      /* ★ V12 AIS: a report about once a second — ITS ARRIVAL MEANS AIS IS ON (a second listener joining a radio somebody
       *  else put there); `ais_off` ended it (the restored config follows); `ais_error` is the refusal, with its reason. */
      case 'ais': {
        const now = Date.now();
        if (!this.aisExit.accept(now)) return true;   // ★ a ghost after our own off
        const r = aisSanitise(msg);
        if (!r) return true;
        if (!this.aisHeld || now - this.aisHealHeldAt > 3000) {
          this.aisHealHeldAt = now;
          holdNativeHealing(VibeServerClient.AIS_HOLD_MS, this.aisHeld ? 'AIS running' : 'server reports AIS', this.aisHeld);
        }
        this.wholeOthersOff('ais');   // ★ one whole-radio mode at a time — see wholeOthersOff
        this.aisHeld = true;
        this.wholeLastAt.ais = now;
        this.callbacks.onAis?.(r);
        return true;
      }
      /* ★ V12 AIRCRAFT DATALINK: as AIS — a report's arrival MEANS the mode is on; `avdata_off` ended it; `avdata_error`
       *  the refusal, with its reason. Parsed defensively (services/aviation.ts parseAvReport). */
      case 'avdata': {
        if (!this.avExit.accept(Date.now())) return true;   // ★ a ghost after our own off
        const r = parseAvReport(msg);
        if (!r) return true;
        this.avdataHeld = true;
        this.callbacks.onAvdata?.(r);
        return true;
      }
      case 'avdata_off':
        this.avExit.offConfirmed(Date.now());
        this.avdataHeld = false;
        this.callbacks.onAvdata?.(null);
        return true;
      case 'avdata_error':
        this.avdataHeld = false;
        this.callbacks.onAvdata?.(null, dabSafeText(msg.why, 200) || 'The aircraft datalink is not available on this receiver');
        return true;
      /* ★ V12 RADIOSONDES: as the datalink — a report MEANS the mode is on; `sondes_off` ended it; `sondes_error` refused. */
      case 'sondes': {
        if (!this.sdExit.accept(Date.now())) return true;   // ★ a ghost after our own off
        const r = parseSondeReport(msg);
        if (!r) return true;
        this.sondesHeld = true;
        this.callbacks.onSondes?.(r);
        return true;
      }
      case 'sondes_off':
        this.sdExit.offConfirmed(Date.now());
        this.sondesHeld = false;
        this.callbacks.onSondes?.(null);
        return true;
      case 'sondes_error':
        this.sondesHeld = false;
        this.callbacks.onSondes?.(null, dabSafeText(msg.why, 200) || 'Radiosondes are not available on this receiver');
        return true;
      /* ★ V12 THE VOR / ILS MAP: as the sondes — a report MEANS the mode is on; `vormap_off` ended it; `vormap_error` refused. */
      case 'vormap': {
        if (!this.vmExit.accept(Date.now())) return true;   // ★ a ghost after our own off
        const r = vorMapSanitise(msg);
        if (!r) return true;
        this.vormapHeld = true;
        this.callbacks.onVormap?.(r);
        return true;
      }
      case 'vormap_off':
        this.serverTakesDial();   // ★★★ 12-14 the view that follows is the server's (someone else may have ended the mode)
        this.vmExit.offConfirmed(Date.now());
        this.vormapHeld = false;
        this.callbacks.onVormap?.(null);
        return true;
      case 'vormap_error':
        this.vormapHeld = false;
        this.callbacks.onVormap?.(null, dabSafeText(msg.why, 200) || 'The VOR / ILS map is not available on this receiver');
        return true;
      /* ★★ V12 SATELLITES — the picker's list, the lock's readout, a pass's sky track (src/services/satellites.ts). */
      case 'sat_list': { const l = parseSatList(msg); if (l) this.callbacks.onSatList?.(l); return true; }
      case 'sat': {
        const pk = parseSatPicked(msg);   // ★★★ SATELLITE MODE: {"state":"picked"} answers a pick — not a readout
        if (pk) { this.callbacks.onSatPicked?.(pk); return true; }
        const pl = parseSatPlaceReply(msg);   // ★★ b101 the answer to a position (a refusal is not the lock's OFF)
        if (pl) { this.callbacks.onSatPlace?.(pl); return true; }
        const r = parseSatReadout(msg); if (r) { this.satFollowApply(r); this.callbacks.onSat?.(r); } return true;   // ★★★ beta94 the dial follows
      }
      case 'sat_track': { const t = parseSatTrack(msg); if (t) this.callbacks.onSatTrack?.(t); return true; }
      // ★★★ beta96 single mode: satellites — the watch view (services/satSingle.ts)
      case 'sat_single': { const s1 = parseSatSingle(msg); if (s1) this.callbacks.onSatSingle?.(s1); return true; }
      case 'sat_hybrid': this.callbacks.onSatHybrid?.(parseSatHybrid(msg)); return true;
      case 'dec_shared': { const l = parseDecShared(msg); if (l) this.callbacks.onDecShared?.(l); return true; }   // ★★★ the room's decoder
      case 'sat_vfob': { const b = parseSatVfoB(msg); if (b) this.callbacks.onSatVfoB?.(b); return true; }   // ★★★ beta92 OPEN IN VFO B
      case 'ais_off':
        this.serverTakesDial();   // ★★★ 12-14 the view that follows is the server's (someone else may have ended the mode)
        this.aisExit.offConfirmed(Date.now());
        if (this.aisHeld) holdNativeHealing(VibeServerClient.AIS_HOLD_MS, 'server reports AIS off');
        this.aisHeld = false;
        this.callbacks.onAis?.(null);
        return true;
      case 'ais_error':
        this.aisHeld = false;
        this.callbacks.onAis?.(null, dabSafeText(msg.why, 200) || 'AIS is not available on this receiver');
        return true;
      /* ★★ The answer to modeResume: ok = the server is in the mode (or going back in — its reports follow); otherwise
       *  `why`, in words, to this listener only. */
      case 'mode_resume': {
        const k = String(msg.mode);
        if (k !== 'adsb' && k !== 'ndb' && k !== 'ism' && k !== 'ais') return true;
        this.callbacks.onModeResume?.(k, Number(msg.ok) === 1, typeof msg.why === 'string' ? dabSafeText(msg.why, 200) : undefined);
        return true;
      }
      case 'ais_trail': {
        const t = aisTrailSanitise(msg);
        if (t) this.callbacks.onAisTrail?.(t.mmsi, t.pts);
        return true;
      }
      case 'iqout':
        this.callbacks.onIqOut?.({
          on: Number(msg.on) === 1, rate: Number(msg.rate) || undefined,
          host: typeof msg.host === 'string' ? dabSafeText(msg.host, 64) : undefined,
          port: Number(msg.port) || undefined,
          code: typeof msg.code === 'string' ? dabSafeText(msg.code, 16) : undefined,
          token: typeof msg.token === 'string' ? dabSafeText(msg.token, 40) : undefined,
          public: msg.public === true,
          why: typeof msg.why === 'string' ? dabSafeText(msg.why, 160) : undefined,
        });
        return true;
      case 'dab_scan': {
        const st = parseDabScan(msg);
        if (st) this.callbacks.onDabScan?.(st);
        return true;
      }
      case 'fm_scan': {   // ★★ V12: the owner's FM scan — the lock (shared-tuner slot) is all a listener needs of it
        const fs = parseFmScan(msg);
        if (fs) this.callbacks.onFmScan?.(fs);
        return true;
      }
      case 'dab_error':
        this.dabHeld = false;
        this.callbacks.onDab?.(null,
          dabSafeText(msg.why, 160) || 'DAB is not available on this receiver');
        return true;
    }
    return false;
  }

  get isVibe(): boolean { return true; }
}
