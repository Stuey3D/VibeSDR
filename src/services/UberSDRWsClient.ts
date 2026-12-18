// SdrWsClient.ts — the shared WebSocket client for the UberSDR-family protocol.
//
// ★★★ WHY THIS IS A BASE CLASS NOW. VibeServer's protocol was DERIVED from UberSDR's, so for a
//     year one class served both, told apart by a mutable `isVibeServer` flag. That flag was the
//     defect, not the design: the client cannot know which server it is talking to until a
//     MESSAGE arrives (hwinfo), so everything decided at connect time — the reconnect ladder, the
//     bin count, which rate lever to pull — was decided as UberSDR and then retrofitted. Its own
//     comments recorded the damage: "THE LADDER RACE, KILLED AT SOURCE", and a diagnostic reading
//     "set_rate divisor=2 RECEIVED  <- UberSDR lever, on a VibeServer".
//
// ★★★ AND IT LEAKED WELL BEYOND THIS FILE. Because a VibeServer connected AS an UberSDR, the app
//     showed the UberSDR logo on VibeServers, offered UberSDR admin pages that 404, sent the watch
//     to "a screen that does not speak the protocol", and shipped repairVibeserverFavourites() —
//     a migration whose whole job was to DELETE the 'vibeserver' server type as corruption,
//     because nothing downstream could handle it. Five workarounds for one missing case.
//
// ★★ THE SPLIT IS A PRECONDITION, NOT A TIDY-UP. Stuart, 2026-09-08: "VibeSDR is truly its own
//    thing and needs to be separate because everytime we seem to make changes to VibeServer it
//    causes issues on UberSDR and Vice Versa" — and VibeServer is about to gain DAB, ADS-B, AIS,
//    ACARS and DRM, none of which UberSDR has. Every one of those would have been another branch
//    on that flag.
//
// ★ AND THE SHARING IS DELIBERATE, WHICH IS WHY A BASE CLASS IS THE RIGHT SHAPE RATHER THAN TWO
//   COPIES. The website states the formula: VibeDSP + UberSDR = VibeServer. The borrowed half
//   belongs here, in one place, where a fix to it reaches both. What was wrong was never the
//   sharing — it was expressing the sharing as a mutable flag instead of as a type.
//
// ★ SO: this file holds only what BOTH speak. The four places they genuinely differ are protected
//   members overridden by the two subclasses, which know what they are at CONSTRUCTION — so the
//   flag is gone, and with it linkBuiltForVibe, which existed only because the flag flipped late.
//     UberSDRClient.ts    — UberSDR, and nothing else
//     VibeServerClient.ts — VibeServer, and the home for everything above
//
// Audio WS is owned by native VibePowerModule (runs on background thread, survives JS suspension).
// JS only manages the spectrum WS for display.
//
// Binary SPEC frame format (from user_spectrum_websocket.go):
//   Header 22 bytes:
//     [0..3]  magic "SPEC"
//     [4]     version 0x01
//     [5]     flags: 0x01=full float32, 0x02=delta float32, 0x03=full uint8, 0x04=delta uint8
//     [6..13] timestamp uint64 LE (nanoseconds)
//     [14..21] frequency uint64 LE (Hz)
//   Body:
//     full:  binCount × float32 LE
//     delta: uint16 changeCount, then changeCount × {uint16 index, float32 value}
//   8-bit variants: same layout but values are uint8 (0..255 mapped to dBFS range)

import { gateDiag } from './gateDiag';
import 'react-native-get-random-values'; // polyfill for crypto.getRandomValues
import { ungzipToStringCapped } from '../utils/boundedInflate';   // ★ capped: a gzip bomb is dropped, not inflated
import { VibePowerModule } from '../components/AudioPlayer';
import { noteUnhandled, noteDecision } from './protocolLog';
import { guard, guardJson, noteFault, msgKind } from './faultLog';
import { LinkManager, LADDERS, type LinkMode } from './linkManager';
import { uberDivisorFor, lowDataRungFor } from '../assets/wfSpeedCap';

/** ★ Re-exported so each subclass names its own ladder without reaching past this file. */
export const LADDERS_FOR = LADDERS;
import { USER_AGENT, APP_PROTO } from '../constants/version';
import { NativeSpecSocket, nativeSpecSocketAvailable } from './nativeSpecSocket';
import type { NativeLinkStats } from './nativeSpecSocket';

/**
 * ★★★ NAME OURSELVES IN THE QUERY, because the header is not ours to set. React Native's WebSocket
 *     does not reliably send a User-Agent on the upgrade — the platform owns that header — so every
 *     VibeSDR session appeared in an owner's connection log as "—", indistinguishable from a bot,
 *     beside browsers naming themselves in full. Setting the header was the obvious fix and was NOT
 *     enough (Stuart, 2026-08-13: "also no user agent from VibeSDR or Jr still").
 * ★★ The server prefers a real User-Agent and falls back to this, so nothing changes for clients
 *    that can send one. It is the client's own word about itself either way — exactly what a
 *    User-Agent has always been — and it grants nothing.
 */
const CLIENT_Q = `&client=${encodeURIComponent(USER_AGENT)}&proto=${APP_PROTO}`;

/** Powersave target, in frames/sec — an absolute floor, not a divisor. */
const POWERSAVE_FPS = 5;

// ── Types: moved to sdrProtocol.ts (the shared vocabulary) and re-exported for old importers ──
export * from './sdrProtocol';
import type { SDRMode, SDRStatus, SDRCallbacks, IdlePolicy } from './sdrProtocol';
import { MODE_BANDWIDTHS, UPDATE_APP_MESSAGE } from './sdrProtocol';
import type { ShareOut } from './chatShare';
import { uberAuxSend } from './dualServer';   // ★ V12 two servers: an UberSDR on the second voice is tuned down its own socket

// ── Constants ─────────────────────────────────────────────────────────────────

const SPEC_MAGIC    = 0x43455053; // "SPEC" in little-endian uint32
const FLAG_FULL_F32  = 0x01;
const FLAG_DELTA_F32 = 0x02;
const FLAG_FULL_U8   = 0x03;
const FLAG_DELTA_U8  = 0x04;

// binary8 encoding (user_spectrum_websocket.go sendBinary8Spectrum):
//   uint8 = clamp(dBFS, -256, 0) + 256  →  decode: dBFS = uint8 - 256
// (0 = -256 dB, 255 = -1 dB). The previous -160..0 linear mapping was WRONG
// and distorted every dB value entering the waterfall/auto-range/SNR pipeline.
const U8_DBFS_OFFSET = -256;

// View-prediction tuning (anti-thrash — see view/getView below):
// coalesce zoom/pan sends to ≤1 per VIEW_SEND_MS (a fast drum gesture fires at
// 60–120Hz; every request triggers a config echo, so unthrottled gestures flood
// the link), and treat the view as "in flight" until VIEW_SETTLE_MS of send
// quiet, after which the server's acked state is adopted in one step.
const VIEW_SEND_MS   = 33;
const VIEW_SETTLE_MS = 300;

// ── Spectrum starvation watchdog ────────────────────────────────────────────
// The audio WS has a native watchdog (VibePowerModule.reviveIfDead) that runs in
// the background. The spectrum WS had none: its only recovery paths were onclose
// (which a half-open socket never fires) and SDRScreen's AppState `active`
// handler (which never runs while the phone is locked in a pocket). On cellular
// — CGNAT rebinds on cell handover, RRC idle transitions, IP changes — the TCP
// flow is silently invalidated with no FIN/RST, so the socket sat OPEN and
// starving forever. _evalLink() below has ALWAYS computed the `starving`
// condition; it just never acted on it. Audio and tuning healed themselves, the
// waterfall stayed dead. That is the whole bug (field-confirmed 2026-07-13).
//
// Detection is PONG-FIRST and deliberately so. A frame-cadence threshold has to
// distinguish "socket is dead" from "the feed is legitimately slow" — and the
// feed is legitimately slow on purpose (the idle saver's rate divisor, shared
// channels' hardcoded ÷3, and any future battery-saving divisor). The pong is an
// active probe: it does not care what the frame rate is.
const WATCHDOG_TICK_MS  = 2_000;
// Two missed 5s ping cycles plus margin. This is the PRIMARY detector.
const PONG_TIMEOUT_MS   = 12_000;
// Frame-staleness backstop, in case a server answers pings but stops sending.
// Scaled off the divisor we ourselves commanded (see _staleLimitMs) rather than
// off observed gap statistics — which, when the feed has stopped, are describing
// a feed that has stopped.
const STALE_MIN_MS      = 10_000;
// A socket that opened but never delivered a single frame is the reconnect-race
// (Hole 2): the spectrum re-attached to a session the server had already reaped.
// It connects fine, receives nothing, and — being OPEN — never retries.
const NO_FIRST_FRAME_MS = 10_000;
// A flapping cellular path must not thrash the server with session churn: the
// server counts connections. One forced reopen per window, whatever asks for it.
const FORCE_REOPEN_MS   = 15_000;
// How long a reopen waits for audio to confirm the session is alive before going
// ahead regardless (the session may be fine and only the spectrum flow dead).
const AUDIO_WAIT_MS     = 5_000;
// connect() gives native audio 1s to register the session before the spectrum
// subscribes. Every recovery path must honour the same ordering or it races.
const AUDIO_SETTLE_MS   = 1_000;
// Reopens that produced no frames before we stop trusting the session itself and
// re-POST /connection. _openSpectrumWs never re-registers — only connect() does.
const REOPENS_BEFORE_RECHECK = 2;

// ── Client class ──────────────────────────────────────────────────────────────

/** ★ 12-17 the bins of a frame that came without them (_applyNativeLight) — one shared empty array, never written. */
const EMPTY_BINS: Float32Array = new Float32Array(0);

export abstract class UberSDRWsClient {
  /** The last eye grids — kept between the rdsx messages that omit them (eyeEvery). */
  private lastEye = { P: '', S: '', R: '' };
  /* ── THE FOUR PLACES THE TWO PROTOCOLS GENUINELY DIVERGE ────────────────────────────────
   *  Every one of these used to be `this.isVibeServer ? … : …` evaluated at a moment when the
   *  answer was not yet known. A subclass answers them by existing. */

  /** `&bins=N` — VibeServer honours a requested bin count; UberSDR sends its own. */
  protected abstract binsSuffix(): string;
  /** Which rung ladder the link controller starts on. Chosen at construction, never rebuilt. */
  protected abstract ladderFor(): number[];
  /** The frame-rate lever this server actually has. UberSDR speaks divisors off its own full
   *  rate; VibeServer takes an absolute fftRate. Sending the wrong one is the bug that read as
   *  "Auto crawled while Full reached 20 on the same server". */
  protected abstract sendRateLever(): void;
  /** Powersave, in whichever lever this server understands. */
  protected abstract sendPowersaveLever(targetFps: number): void;
  /** True for a VibeServer. Read by the UI to offer advanced RDS and the right admin pages. */
  abstract get isVibe(): boolean;

  private baseUrl:   string;
  readonly uuid:     string; // shared with native audio WS
  protected callbacks: SDRCallbacks;   // ★ protected: a subclass's own messages report through them

  protected spectrumWs:   WebSocket | null = null;   // ★ protected: the subclasses send their own rate lever
  private reconnectTimer: ReturnType<typeof setTimeout> | null = null;
  private destroyed = false;

  private bins: Float32Array = new Float32Array(1024);
  private status: SDRStatus = {
    frequency:     14_074_000,
    mode:          'usb',
    bandwidthLow:  50,    // usb defaults — kept in sync via MODE_BANDWIDTHS
    bandwidthHigh: 2700,
    binCount:       1024,
    binBandwidth:   0,
    centerHz:       0,
    bwHz:           0,
  };

  // ── View prediction (anti-thrash) ───────────────────────────────────────
  // The server echoes a config after EVERY zoom/pan (sendStatus fires even for
  // no-ops). During a fast gesture many requests are in flight at once and the
  // echoes replay every intermediate state one RTT late — applied directly to
  // the UI they thrash the band plan/needle (the "multi-colour flash"), and
  // gestures that re-base on this stale acked state compute wrong targets, so
  // the view can land at an old zoom/tune. Fix: keep a *predicted* view that
  // updates synchronously on every send. Gestures read getView(), frames are
  // rendered under the predicted geometry while in flight, and the acked truth
  // (server snaps binBandwidth to a ladder, so its answer always wins) is
  // adopted in one clean step once sends go quiet.
  // Tunable frequency range (Hz). Default = UberSDR HF limits (10 kHz–30 MHz).
  // V4 local hardware widens this to the RTL-SDR's range.
  minHz = 10_000;
  maxHz = 30_000_000;
  // Max zoom-OUT span (Hz). 0 = use maxHz. Local hardware reports its full
  // device bandwidth via config.maxBandwidth so you can't zoom out past it.
  private maxSpanHz = 0;

  // VFO lock / waterfall panning (see SDRBackend.setFollowMode/panSpan).
  // followVfo=true reproduces today's behaviour: tune() recentres the view.
  private followVfo = true;
  // Local hardware only — set by the adapter from the device config. Drives the
  // movable Fs pan window in panSpan(). Default = the 2.4 MS/s RTL-SDR rate.
  /**
   * The on-device shim OR a LAN VibeServer — both are the same shim binary, and
   * both speak `fftRate` rather than UberSDR's `set_rate` divisor.
   *
   * ★★ SETTING THIS ALSO SETS isVibeServer, and that is the whole fix. The
   * backend-specific policy (which ladder, which rate lever, whether to ask for
   * fewer bins) was being decided from `isVibeServer`, which only became true
   * when `hwinfo` ARRIVED — a message, so necessarily after the socket opened and
   * after the controller had already acted. Measured on the wire 2026-07-26:
   *
   *   WS UPGRADE /ws/user-spectrum?...&mode=binary8     ← no bins=, flag still false
   *   DIAG set_rate divisor=2 RECEIVED                  ← UberSDR lever, on a VibeServer
   *   fft rate: 5.0 (engine 20.0)  →  emit 2.5 fps      ← server halving, obediently
   *
   * The controller started on UberSDR's ladder at rung 2, sent divisor 2, and the
   * server dropped every other frame FOREVER — nothing resets that divisor. Then
   * hwinfo arrived, the ladder was rebuilt and fftRate started being used
   * correctly, so everything downstream looked right while the output stayed
   * halved. Days of "the link controller is broken" traced to one flag set late.
   *
   * ★ `isLocal` has been known since construction all along. Decide from what you
   * already know, never from what is still in flight.
   */
  /* ★ This used to also set isVibeServer, "and that is the whole fix" for a race that no longer
   *  exists: a local shim is a VibeServer because VibeServerClient is what gets constructed. */
  set isLocal(v: boolean) { this._isLocal = v; }
  get isLocal(): boolean { return this._isLocal; }
  private _isLocal = false;
  localSampleRate = 2_400_000;
  // VibeServer PIN: a pre-computed "&vs_nonce=&vs_auth=" suffix appended to the
  // spectrum WS URL so a PIN-protected server accepts the upgrade. Empty otherwise.
  authSuffix = '';
  /**
   * ★★★ ADMIN ON THE CONNECT URL, NOT AFTER THE SOCKET IS OPEN.
   *
   *     `adminUnlock()` proves admin over an ALREADY-OPEN socket, which is fine for unlocking
   *     controls mid-session and useless for the two cases that matter most: a receiver that is
   *     BUSY, and one that is holding us on a COOLDOWN. Both are refused during the handshake —
   *     before any message can be sent — so the owner is turned away from their own radio and the
   *     password they hold never gets read. The server checks these query parameters at accept
   *     time, ahead of both refusals, which is precisely why they have to be here.
   * ★ Challenge-response (`vs_admin_nonce` + `vs_admin_auth`) or a minted `vs_admin_ticket`; the
   *   password itself never crosses the link. Empty for everyone who is not an admin.
   */
  adminSuffix = '';

  /**
   * Carry an admin credential on every socket this client opens from now on.
   *
   * ★★★ SDRScreen HAS BEEN CALLING `setAdminAuth` SINCE THE PICKER'S ADMIN BOX WAS BUILT, AND IT
   *     DID NOT EXIST. The call site is `(c as any).setAdminAuth?.(…)` — optional-chained, so a
   *     missing method is not an error, not a warning, and not a crash: it is simply nothing
   *     happening, for ever. The credential never reached the connect URL, so an owner who
   *     unlocked at the picker was still refused by a FULL radio — the one job that box exists to
   *     do (found 2026-08-13 while chasing a connection error at that very box).
   * ★★ THE LEADING `&` IS NORMALISED HERE. resolveVibeAdminAuth returns "&vs_admin_nonce=…" WITH
   *    one and a minted ticket comes back as "vs_admin_ticket=…" WITHOUT — and these are pasted
   *    straight into a query string. One of the two would have produced
   *    "…&mode=binary8vs_admin_ticket=…": a malformed URL, refused at the handshake, which reads
   *    to a user as exactly the connection error they reported. Fixing it at the join means
   *    neither caller has to remember.
   */
  setAdminAuth(q: string) {
    const t = (q || '').trim();
    this.adminSuffix = !t ? '' : (t.startsWith('&') ? t : '&' + t);
  }

  private view = { centerHz: 0, binBandwidth: 0 };
  private pendingView: { frequency: number; binBandwidth: number } | null = null;
  private lastSendAt   = 0;
  private sendTimer:   ReturnType<typeof setTimeout> | null = null;
  private settleTimer: ReturnType<typeof setTimeout> | null = null;

  constructor(baseUrl: string, uuid: string, callbacks: SDRCallbacks, password?: string) {
    this.baseUrl   = baseUrl.replace(/\/+$/, '');
    this.uuid      = uuid;
    this.callbacks = callbacks;
    this.password  = password ?? null;
  }

  /** Bypass password (rate-limit/ban bypass) — appended to every WS URL,
   *  exactly like the skin's window.bypassPassword. */
  private password: string | null = null;
  private _binsSuffix(): string { return this.binsSuffix(); }

  private _pwSuffix(): string {
    return this.password ? `&password=${encodeURIComponent(this.password)}` : '';
  }

  // ── Public API ─────────────────────────────────────────────────────────────

  /** Where this receiver's OWNER wants you to start. Every UberSDR publishes it at
   *  `/api/description` as `default_frequency` (Hz) + `default_mode`, and they differ per site —
   *  648 kHz AM on one, 7.1 MHz LSB on another, 14.1 MHz CWU on a third.
   *
   *  ★ This is the ONLY source. Two things look like it and are not:
   *    - the spectrum `config.centerFreq` is the WINDOW CENTRE (15 MHz on a 0-30 MHz span);
   *    - the instances directory has no such field and its `public_url` is bare.
   *    The web client's `?freq=…&mode=…` URL is written by its own JS from this same endpoint —
   *    a symptom, not the source.
   *
   *  Best-effort: a slow, silent or incomplete answer just leaves the caller's tune standing. */
  private async _serverDefault(): Promise<{ frequency?: number; mode?: SDRMode }> {
    // Local hardware and the VibeServer shim publish no such endpoint, and their tune is per-device
    // rather than operator-chosen. Skip rather than spend the timeout on a request that cannot
    // succeed. (The watch guards the same case as `!isVibe`.)
    if (this.isLocal) return {};
    try {
      const ctl = new AbortController();
      const t = setTimeout(() => ctl.abort(), 5000);
      const r = await fetch(`${this.baseUrl}/api/description`, { signal: ctl.signal });
      clearTimeout(t);
      if (!r.ok) return {};
      const j = await r.json() as { default_frequency?: unknown; default_mode?: unknown };
      const out: { frequency?: number; mode?: SDRMode } = {};
      if (typeof j.default_frequency === 'number' && j.default_frequency > 0) {
        out.frequency = Math.round(j.default_frequency);
      }
      if (typeof j.default_mode === 'string' && j.default_mode.toLowerCase() in MODE_BANDWIDTHS) {
        out.mode = j.default_mode.toLowerCase() as SDRMode;
      }
      return out;
    } catch { return {}; }
  }

  async connect(frequency = 14_074_000, mode: SDRMode = 'usb', opts?: { allowServerDefault?: boolean }) {
    this.destroyed = false;
    // No remembered tune for this instance, so ask the receiver where it wants us. Only ever on a
    // first visit — a saved tune always wins and the screen does not set this flag then.
    if (opts?.allowServerDefault) {
      const d = await this._serverDefault();
      if (this.destroyed) return;
      if (d.frequency) frequency = d.frequency;
      if (d.mode) mode = d.mode;
    }
    this.status.frequency = frequency;
    this.status.mode = mode;
    // ★★★ WHAT WE ASKED FOR, SO IT CAN BE RE-ASSERTED. The server LANDS a new session on the
    //     owner's chosen frequency — deliberately — and does it during the handshake, i.e. AFTER
    //     this. So a client restoring its remembered tune ended up showing one frequency while the
    //     radio sat on another: the readout said 106.8 MHz WFM and the spectrum was the AM
    //     broadcast band, playing Radio Caroline on 648 kHz. One manual tune fixed it, which is
    //     exactly the shape of a client that never told the server where it wanted to be
    //     (Stuart, 2026-08-15, on both the app and the browser, every multi-radio server).
    // ★★ Only when the caller has a tune to restore. With allowServerDefault the server's landing
    //    IS the answer and must not be argued with — that is a new listener with no memory, which
    //    is the case the landing frequency exists for.
    this.wantTune = opts?.allowServerDefault ? null : { frequency, mode };
    // Mirror the server's per-mode bandwidth defaults for the CONNECT mode
    // too (setMode already does) — without this, connecting in a restored
    // non-USB mode kept the constructor's USB edges and the first emission
    // overwrote the screen's correct values (AM showing only one sideband).
    const cbw = MODE_BANDWIDTHS[mode];
    if (cbw) { this.status.bandwidthLow = cbw[0]; this.status.bandwidthHigh = cbw[1]; }
    // The screen already set its own state from the tune it passed in, so if the receiver sent us
    // somewhere else it has to be told — otherwise the readout shows one frequency while the audio
    // plays another.
    if (opts?.allowServerDefault) this.callbacks.onStatus({ ...this.status });

    try {
      await this._checkConnection();
      // Native VibePowerModule opens the audio WS — give it 1s to register the
      // session on the server before the spectrum WS subscribes.
      setTimeout(() => {
        if (!this.destroyed) this._openSpectrumWs();
      }, 1000);
    } catch (e: unknown) {
      const msg = e instanceof Error ? e.message : String(e);
      this.callbacks.onError('Connection check failed: ' + msg);
    }
  }



  /** ★ A message only ONE server speaks. Return true if handled; the base speaks neither DAB nor
   *  anything else UberSDR lacks, so it returns false and the unhandled-type log still fires for
   *  a message genuinely nobody expected. */
  protected handleServerMessage(_msg: Record<string, unknown>): boolean { return false; }

  /** Send one control message on the spectrum socket, or drop it if the socket is not up.
   *  ★ DROPPING IS THE RIGHT ANSWER HERE and the wrong one elsewhere: these are commands the user
   *  just issued about the state the radio is in NOW. Queueing one across a reconnect replays a
   *  stale intent onto a session that has moved on. Anything that MUST survive a reconnect is
   *  re-sent from the onopen path, deliberately, by name. */
  protected sendSpectrum(msg: Record<string, unknown>): boolean {
    if (!this.spectrumWs || this.spectrumWs.readyState !== WebSocket.OPEN) return false;
    try { this.spectrumWs.send(JSON.stringify(msg)); return true; } catch { return false; }
  }

  /** Tune to a new frequency (and optionally mode). Sends to native audio WS + spectrum WS. */
  tune(frequency: number, mode?: SDRMode, opts?: { recenter?: boolean }) {
    const prevFreq = this.status.frequency;   // ★ read BEFORE it is overwritten — see sameSpot below
    this.lastLocalTuneAt = Date.now();   // ★ so the server's echo is not read as somebody else
    if (frequency) this.status.frequency = frequency;
    if (mode)      this._adoptMode(mode);      // ★ the passband travels with it — see _adoptMode
    this._routeTune(frequency, mode ?? this.status.mode);
    // Re-centre spectrum on new frequency so waterfall follows the VFO — only
    // when locked (followVfo) or a discrete jump forces it (opts.recenter).
    // Unlocked continuous tuning leaves the view put so the user can pan freely.
    // Goes through the coalesced view sender — a fast VFO drum spin fires per
    // step, and per-step recentres flood the link with config echoes. (Audio
    // tune above stays per-event via native, so tuning feel is unaffected.)
    /* ★★★ A TUNE TO WHERE WE ALREADY ARE IS NOT A TUNE, AND MUST NOT MOVE THE CAPTURE.
     *
     *  The recentre below is right for a real move — the waterfall follows the dial. But it also
     *  fired for a tune to the SAME frequency, and on a shared receiver that is not harmless: the
     *  zoom reaches the server's pan handler, which moves rtlCenter and PHYSICALLY RETUNES THE
     *  DONGLE. The VFO never changes, so every readout still says the right number while the
     *  capture window slides underneath everybody listening.
     *
     *  ★★ MEASURED ON STUART'S XCOVER, 2026-09-11, in the server's own log:
     *       audio WS connected … shared
     *       spectrum WS connected — listener 2 of 10
     *       retune -> 96100.000 kHz (was 96100.000, centre 95720.000)
     *       deferred retune applied: dongle -> 96100000 Hz
     *     A tune to 96.100 while already on 96.100 — and the capture centre moved 380 kHz. Both
     *     listeners heard analogue mistuning with a correct frequency box: "soon as the iphone
     *     connected they both had static like the iphone nudged the tuning when it connected". He
     *     had not retuned anything.
     *
     *  ★★ AND IT EXPLAINS THE CURE. "it needs to move a few hundred KHz to get it to produce clean
     *     signal again" — a small nudge re-runs the same no-op-ish path, while a big one crosses
     *     the server's recentre threshold and re-derives the placement from scratch.
     *
     *  ★ The server's own note says this "bites hardest exactly where it is least acceptable: ON
     *    CONNECT. The client restores its zoom and its tune milliseconds apart" — the fault was
     *    known from that end and never closed from this one.
     *  ★ A REAL move still recentres, including on a shared dial: there the whole room follows the
     *    dial by design, which is the point of sharing it. Only the no-op is suppressed, so nothing
     *    a person actually does changes. `mode` counts as a move too — a new demodulator wants its
     *    passband in view even at the same frequency. */
    const sameSpot = !!frequency && Math.abs(frequency - prevFreq) < 1 && !mode;
    /* ★★★ OUTSIDE THE CAPTURED WINDOW THERE IS NOTHING TO PAN TO (Stuart, 2026-09-20). Unlocked means "leave
     *  the view where it is so I can pan", and that is right INSIDE the window — but a tune beyond the captured
     *  span asks the radio for something it is not receiving, so the server keeps its centre, the VFO sits off
     *  the end of the view, and the waterfall goes black. On a SHARED dial it goes black for everybody: he
     *  tuned the iPhone from 96.1 to 99.7, the capture stayed at 96.1, and both his screens emptied.
     *  ★★ So the lock governs panning, not reachability: past the edge we always re-centre. */
    const captureSpan = Number(this.status.bwHz) || 0;
    const viewBb = this.view.binBandwidth || this.status.binBandwidth;
    const viewSpan = viewBb ? viewBb * (this.status.binCount || 0) : 0;
    const refCentre = this.view.centerHz || this.status.centerHz;
    const beyondCapture = !!frequency && captureSpan > 0 && refCentre > 0
                       && Math.abs(frequency - refCentre) > captureSpan * 0.45;
    const beyondView    = !!frequency && viewSpan > 0 && refCentre > 0
                       && Math.abs(frequency - refCentre) > viewSpan * 0.5;
    if ((this.followVfo || opts?.recenter || beyondCapture || beyondView) && !sameSpot) {
      const bb = this.view.binBandwidth || this.status.binBandwidth;
      if (bb) this.zoom(frequency, bb);
      else    this.pan(frequency); // no geometry known yet — let server keep its bin_bw
    }
  }

  /** Locked (true) = view follows the VFO. See SDRBackend.setFollowMode. */
  setFollowMode(follow: boolean) { this.followVfo = follow; }

  /** Real captured bandwidth (Hz) of the local device. The shim reports it as
   *  config.maxBandwidth → maxSpanHz, which tracks the ACTUAL sample rate /
   *  bandwidth mode. localSampleRate (from JS hw config) is only a fallback —
   *  it can lag the device, which made the pan wall land in the wrong place. */
  captureBandwidth(): number {
    return this.maxSpanHz > 0 ? this.maxSpanHz : this.localSampleRate;
  }

  /** Margin keeping the VFO inside the usable capture — MUST match the shim's
   *  viewDongleMargin(): above the 50 kHz auto-retune threshold AND clear of the
   *  RTL anti-alias rolloff (~10%, e.g. a 250 kHz mode is only ~192 kHz usable). */
  private localMargin(fs: number): number { return Math.max(fs * 0.10, 60_000); }

  /** Current display half-span (Hz). */
  private viewHalfSpan(): number {
    const bw = (this.view.binBandwidth || this.status.binBandwidth) * (this.status.binCount || 1);
    return (bw > 0 ? bw : this.status.bwHz) / 2;
  }

  /** The dongle / RF-centre frequency the shim is parked at, derived the same
   *  way the shim does (dongleForView): the dongle follows the view but is
   *  clamped so the VFO stays captured, then locks. Drives the RF-centre marker
   *  and the capture-window walls. (No protocol field — pure mirror.) */
  rfCenterHz(): number {
    if (!this.isLocal) return this.status.centerHz;
    const fs = this.captureBandwidth();
    const lim = fs / 2 - this.localMargin(fs);
    const vfo = this.status.frequency;
    return Math.max(vfo - lim, Math.min(vfo + lim, this.status.centerHz));
  }

  panSpan(): { loHz: number; hiHz: number; movable: boolean } {
    if (this.isLocal) {
      // The DISPLAY centre can roam across the whole captured band: the dongle
      // follows the view to VFO ± (Fs/2 − M), then locks, and the shim's crop
      // offset carries the view on to the capture edge (a further Fs/2 − cropHalf
      // beyond the dongle). So the reachable view centre = VFO ± (Fs − M − cropHalf).
      // Clamped directly (centre-bounds) — see SDRScreen.onWfPanDelta movable branch.
      const fs = this.captureBandwidth();
      const reach = Math.max(0, fs - this.localMargin(fs) - this.viewHalfSpan());
      const vfo = this.status.frequency;
      return { loHz: vfo - reach, hiHz: vfo + reach, movable: true };
    }
    return { loHz: this.minHz, hiHz: this.maxHz, movable: false }; // full HF range
  }

  /** Update internal state only — used when native already sent the tune (e.g. lock screen skip). */
  syncFrequency(frequency: number, mode?: SDRMode) {
    if (frequency) this.status.frequency = frequency;
    if (mode)      this._adoptMode(mode);      // ★ see _adoptMode
  }

  /* ★★★ A MODE IS NEVER JUST A MODE — IT CARRIES ITS PASSBAND. setMode() has always mirrored
   *     MODE_BANDWIDTHS because the server applies that table on every mode change and never
   *     reports the result back. Every OTHER place that changed `status.mode` set the mode ALONE,
   *     so the edges stayed at whatever the last mode used.
   *  ★★★ WHAT THAT LOOKED LIKE: connect to a WFM receiver while the app is restoring a remembered
   *     USB session, the server lands us on 96.6 WFM, we adopt its mode — and the VFO stays drawn
   *     at USB's few kHz while the audio plays broadcast FM perfectly. Stuart: "it shows and is
   *     decoding WFM but the VFO itself is super narrow as if it was in AM mode or NFM until I
   *     click WFM again." Clicking the mode button worked because THAT path went through setMode.
   *  ★ One helper, used by every path that can change the mode, so a future one cannot forget. */
  private _adoptMode(mode: SDRMode) {
    this.status.mode = mode;
    const bw = MODE_BANDWIDTHS[mode];
    if (bw) { this.status.bandwidthLow = bw[0]; this.status.bandwidthHigh = bw[1]; }
  }

  setMode(mode: SDRMode) {
    this.status.mode = mode;
    // Server applies these defaults on every mode change (websocket.go —
    // "These match the defaults in app.js setMode()"). It never reports
    // bandwidth back, so mirror the exact table to stay in sync.
    const bw = MODE_BANDWIDTHS[mode];
    if (bw) { this.status.bandwidthLow = bw[0]; this.status.bandwidthHigh = bw[1]; }
    this._routeTune(this.status.frequency, mode);   // ★ one route — see _routeTune
  }

  setBandwidth(low: number, high: number) {
    this.status.bandwidthLow  = low;
    this.status.bandwidthHigh = high;
    // Local shim (on-device or a remote VibeServer): the demod runs server-side
    // and its audio WS is NOT owned by VibePowerModule, so sendBandwidth() is a
    // no-op there. Send over the spectrum WS control channel — handleControl's
    // 'bandwidth' case applies it. UberSDR keeps the native audio-WS path.
    if (this.isLocal) this._sendCtl({ type: 'bandwidth', bandwidthLow: low, bandwidthHigh: high });
    // ★★ V12 two servers: on the second voice the filter goes down ITS socket (dualServer.uberAuxSend), never the engine.
    else if (!uberAuxSend(this.uuid, { type: 'tune', bandwidthLow: low, bandwidthHigh: high })) VibePowerModule?.sendBandwidth(low, high);
  }

  // Frequency MUST be an integer — server unmarshals into uint64 and rejects
  // fractional JSON numbers. Centre clamp 10kHz–30MHz per server limits.
  // binBandwidth clamped so total span never exceeds the 30MHz HF range —
  // the server ladder passes large values through unchecked and a runaway
  // zoom-out wedges the session.
  zoom(frequency: number, binBandwidth: number) {
    /* ★★★ THE VIEW CENTRE IS NOT A TUNE REQUEST — DO NOT CLAMP IT TO THE TUNER'S RANGE.
     *
     *  This was `Math.max(this.minHz, …)`, and for every VibeServer connection minHz is
     *  LOCAL_CAPS.freqRange[0] = 100 kHz — the RTL-SDR's floor, applied to whatever radio is
     *  actually on the far end. On the Pi's Airspy HF+ (1 kHz up) a view centred on MSF at 60 kHz
     *  was silently rewritten to 100 kHz, so every zoom closed in on 100 kHz and walked the VFO
     *  off the left edge until MSF and DCF77 could not be zoomed into at all (Stuart, 2026-09-03).
     *  ★★ AGENTS.md's "ELSE MEANS DONGLE", exactly: a limit that belongs to ONE radio applied to
     *     all three because the local path was written when the RTL-SDR was the only one.
     *
     *  ★★★ MEASURED, not assumed. Probing the shim directly: ask for centre 60000 with a 48 kHz
     *      span and it answers `centerFreq: 60000` and puts 60000 in every frame header — it
     *      honours a window running below the radio's lowest tunable frequency and simply sends
     *      the dead space, which is what the web client shows and what Stuart asked for ("the web
     *      client isnt afraid to show dead space to keep the VFO in the centre"). The device log
     *      then showed anchor=60000 going in and {"frequency":100000} going out, which is where
     *      the 40 kHz went.
     *  ★ The SPAN is still capped below — that is a real client-side limit (render artefacts and a
     *    runaway zoom-out wedging the session). Only the CENTRE clamp goes, and the server remains
     *    the authority on what it will serve.
     */
    const f = Math.round(frequency);
    const n  = this.status.binCount || 1024;
    // Max-zoom floor: 6 kHz total span (3 kHz per sideband — one SSB
    // channel both sides). The server goes deeper but past this the
    // spectrum shows artefacts and looks frozen even though it isn't
    // (device-confirmed on both platforms 2026-06-12).
    const spanCap = this.maxSpanHz > 0 ? this.maxSpanHz : this.maxHz;
    const bb = Math.max(6_000 / n, Math.min(binBandwidth, spanCap / n));
    /* ★★★ CENTRED WHILE THE VIEW ALLOWS IT, THEN SHIFTED — Stuart, 2026-09-22, zooming out from
     *  648 kHz: "the VFO stays centred and the spectrum and waterfall moves underneath it and once
     *  zoom is complete the VFO then snaps to its correct location". The caller anchors every zoom
     *  on the VFO (zoomAnchorHz), so we kept DRAWING it centred while the span grew past what the
     *  receiver covers; the real centre only arrived with the server's config, and the needle
     *  jumped. Predict what the geometry actually permits and there is nothing left to snap.
     *  ★★ FROM THE BACKEND'S OWN RANGE (panSpan), never a constant: clamping the view to the
     *     RTL-SDR's 100 kHz floor is what once made MSF at 60 kHz unzoomable on the HF+ — see the
     *     note at the top of this method. An UberSDR reports the receiver's real coverage.
     *  ★ A span wider than the whole range has no centre to choose: show the range itself. */
    const span = bb * n;
    const { loHz, hiHz } = this.panSpan();
    let c = f;
    if (hiHz > loHz) {
      c = (hiHz - loHz) <= span
        ? (loHz + hiHz) / 2
        : Math.min(Math.max(f, loHz + span / 2), hiHz - span / 2);
    }
    this.view.centerHz     = c;
    this.view.binBandwidth = bb;
    this._sendView(Math.round(c), bb);
  }

  pan(frequency: number) {
    // ★ Same rule as zoom(): panning the VIEW is not tuning, so the tuner's range does not bound
    //   it. Clamping here hid the low end of every radio that reaches below the RTL-SDR's floor.
    const f = Math.round(frequency);
    this.view.centerHz = f;
    this._sendView(f, this.view.binBandwidth || this.status.binBandwidth);
  }

  // ── VibeServer hardware controls (client drives the remote radio) ─────────
  // Sent over the spectrum WS control channel; the shim applies them server-side.
  private _sendCtl(obj: Record<string, unknown>) {
    const ws = this.spectrumWs;
    if (ws && ws.readyState === WebSocket.OPEN) ws.send(JSON.stringify(obj));
  }
  setHwGain(tenthDb: number, auto: boolean) {
    this._sendCtl(auto ? { type: 'gain', auto: true } : { type: 'gain', value: tenthDb });
  }
  setHwBiasT(on: boolean) { this._sendCtl({ type: 'biasT', on }); }
  /** Say one of the canned phrases on a shared-dial receiver.
   *  ★★ AN ID, NEVER TEXT. The vocabulary is fixed server-side (`chatPhrases()` in the shim) and
   *  an unknown id is dropped there, so this channel cannot carry free text in either direction —
   *  which is what removes the moderation burden, the abuse vector and the translation problem in
   *  one go, and is the only reason a one-person operator can run this at all.
   *  ★ The server also rate-limits to one phrase per 3s per session; that is flood control, not
   *    moderation. Nothing here can be offensive, but anything can be repeated. */
  say(id: string) { this._sendCtl({ type: 'say', id }); }
  /** ★★ A station share (chatShare.ts builds it — numbers and closed-list ids, NEVER a label). Sent
   *  as built: the server reads only the fields it knows and names the station itself. */
  share(out: ShareOut) { this._sendCtl({ ...out }); }
  setHwAgc(on: boolean)   { this._sendCtl({ type: 'agc', on }); }
  setHwPpm(ppm: number)   { this._sendCtl({ type: 'ppm', value: Math.round(ppm) }); }
  /** ★★★ FM DE-EMPHASIS — tau in SECONDS (0 = off, 50e-6 EU/UK, 75e-6 Americas).
   *
   *  These two were MISSING, and their absence is why both controls did nothing on a networked
   *  server: SDRScreen called the LOCAL USB module for them, which on a remote VibeServer is an
   *  idle shim while the server does the decoding. The server has always accepted them and the web
   *  client has always sent them — the app was the only client that never did. Found on a Mac
   *  against VibeServer with an Airspy (Stuart, 2026-07-30), and de-emphasis is the first thing an
   *  FM-DXer reaches for: Hans picked it up immediately the first time he used VibeServer. */
  setDeemph(tau: number)  { this._sendCtl({ type: 'deemph', tau }); }
  setStereo(on: boolean)  { this._sendCtl({ type: 'stereo', on }); }

  /** ★★★ THE AUDIO DSP CONTROLS — THE SAME BUG AS DE-EMPHASIS ABOVE, ONE LAYER DEEPER.
   *  Noise reduction, squelch and the auto-notch worked on rtl_tcp and local hardware (where the
   *  DSP is OURS, on-device) and in the web client (which sends these) — and did NOTHING from the
   *  app on a VibeServer, because there was no wire path at all. Stuart, 2026-07-31.
   *
   *  ★★ The server has implemented them all along, and its own comment says who for:
   *    local_sdr_shim.cpp:2437 — "…the on-device JS via JNI, so a REMOTE client (web or phone) had
   *    no way to touch them. Exposing them here gives BOTH remote clients the same audio controls
   *    the local app has."
   *  Built for both remote clients; only the web one was ever connected.
   *
   *  ★ TEST THESE ON A VIBESERVER, NOT ON rtl_tcp. rtl_tcp passes whether or not the wire command
   *  exists, which is exactly how this got through twice. */
  /** ★ NOT `setNr` — that name is already taken on SDRBackend by OWRX's setNr(threshold: number),
   *  which means something else entirely. Two meanings on one name is how the next bug gets
   *  written; the distinct name is deliberate. */
  setNrEnabled(on: boolean, strength?: number) {
    const m: Record<string, unknown> = { type: 'nr', on };
    // Server clamps to 0..1 itself; send only when we have a value so "toggle" stays a toggle.
    if (typeof strength === 'number' && Number.isFinite(strength)) m.strength = strength;
    this._sendCtl(m);
  }
  /** db <= -100 means OFF — the server's convention, and the app's own. */
  setSquelchDb(db: number) { this._sendCtl({ type: 'squelch', db }); }
  setNotch(on: boolean)    { this._sendCtl({ type: 'notch', on }); }
  // ── The broadcast-FM treatments (VibeServer 3.1) ────────────────────────────────────────────
  // ★★★ FOUR FAULTS, FOUR SWITCHES, and they are NOT interchangeable: NR answers continuous NOISE,
  //     IMS answers a REFLECTION too weak for CEQ, CEQ answers a REFLECTION, NB answers IMPULSES. Measured on
  //     the server, they want opposite actions — narrowing the IF costs up to 10 dB against noise
  //     and gains 10 dB against a close neighbour — so one combined control would be actively
  //     wrong as well as unhelpful.
  // ★★ SHARED, like NR and the notch have always been: one DSP chain per radio, so these change
  //    what every listener on that receiver hears. The server gates them accordingly.
  /** Weak-signal noise treatment: stereo high-blend + audio high-cut. Works in mono too. */
  setWeakProc(on: boolean) { this._sendCtl({ type: 'wsp', on }); }
  /** IMS — multipath suppression (blends L-R by measured multipath depth); see the shim. */
  setIms(on: boolean)      { this._sendCtl({ type: 'ims', on }); }
  setAutoBw(on: boolean)   { this._sendCtl({ type: 'autobw', on }); }
  /** ★ The tuner's IF filter. -1 = AUTO (follows the zoom); 0 = wide open; else a width in Hz. */
  setTunerBandwidth(hz: number) { this._sendCtl({ type: 'tunerbw', value: Math.round(hz) }); }
  /** CEQ — blind channel equaliser, for a reflection. */
  setCeq(on: boolean)      { this._sendCtl({ type: 'ceq', on }); }
  /** Noise blanker — impulse noise only. */
  setNoiseBlanker(on: boolean) { this._sendCtl({ type: 'nb', on }); }
  /** ★ The audio-menu NOISE BLANKER — every mode but WFM (which has its own in the Broadcast FM
   *  row). The web client has had it since the listener NB landed; the app did not (Stuart,
   *  2026-09-15: "noise blanker missing"). Same wire word as the web: `nbx`. */
  setNoiseBlankerHf(on: boolean) { this._sendCtl({ type: 'nbx', on }); }
  setNfmVoice(on: boolean) { this._sendCtl({ type: 'nfmvoice', on }); }
  /** ★ Direct sampling on a REMOTE RTL — the web's dsSeg. The app's handler went only to its own
   *  local dongle, so on a networked server the control did nothing. 0 off, 1 I, 2 Q. */
  setHwDirectSampling(v: 0 | 1 | 2) { this._sendCtl({ type: 'directSampling', value: v }); }

  /** ★★★ TELL THE SERVER SOMEONE IS ACTUALLY HERE — on BOTH sockets, on ACTIVITY.
   *
   *  UberSDR counts down `session_timeout` (read in _checkConnection) and `{"type":"ping"}` resets
   *  it. Their own `idle-detector.js` sends that ping to the AUDIO socket AND the spectrum socket,
   *  on real user activity, throttled to ~10 s. We only ever pinged the SPECTRUM socket, on a blind
   *  5-second timer — so the session timer never saw us and WESSEX dropped Stuart at 4 minutes
   *  while he was sitting there listening (2026-07-30/31).
   *
   *  ★★ NOT a second blind timer. An unconditional keepalive would hold a public receiver's slot
   *  for ever and DEFEAT the operator's own idle kick — precisely the discourtesy recorded in
   *  memory/third_party_receiver_etiquette.md, and the reason the app's 30-minute hand-back exists.
   *  So this is driven by EVIDENCE OF A HUMAN: touches, and decoder output.
   *
   *  ★ The distinction that makes this honest: `session_timeout` is a LIVENESS check — "is anyone
   *  still there?" — so answering it when someone IS there is using the mechanism as intended.
   *  `max_session_time` is a FAIRNESS limit and must never be answered automatically. This only
   *  ever touches the former; the four-hour cap is untouched and still ends the session. */
  noteActivity(): void {
    const now = Date.now();
    if (now - this.lastActivityPing < 10_000) return;   // their throttle, matched
    this.lastActivityPing = now;
    const msg = JSON.stringify({ type: 'ping' });
    // ★ The AUDIO socket is owned by NATIVE (VibePowerModule / VibeStreamModule), not by JS — which
    // is exactly why it was never pinged. `sendAudioCommand` already exists on both platforms and
    // is already typed in AudioPlayer.tsx, so this needs no native change.
    try { if (!uberAuxSend(this.uuid, { type: 'ping' })) VibePowerModule?.sendAudioCommand?.(msg); } catch {}
    try { if (this.spectrumWs?.readyState === WebSocket.OPEN) this.spectrumWs.send(msg); } catch {}
  }
  private lastActivityPing = 0;
  /** Set when the server refused this app as too old — the receiver's web client to offer instead. */
  updateAppWebUrl = '';
  // Capture sample rate = the spectrum span the server sends. The shim restarts
  // the IQ stream and pushes a fresh config, so the waterfall span self-updates.
  setHwSampleRate(rate: number) { this._sendCtl({ type: 'sampleRate', value: Math.round(rate) }); }

  /** Coalesced view sender — keeps only the latest target, sends ≤1/VIEW_SEND_MS
   *  with the final state always delivered (trailing edge). */
  /** ★ Coalesced twin of the native tune — see the note in tune(). Same rhythm as the view sender, so a fast
   *  VFO drum sends a handful of messages rather than one per step. */
  /** ★★★ THE TUNE GOES DOWN THE NATIVE PATH. ONLY. Twice in one evening I tried to be cleverer than
   *  that and made it worse, so the reasoning is written out here rather than rediscovered.
   *
   *  ★★ Attempt 1 — send on BOTH sockets, so whichever is up carries it. Both are normally up, and they
   *     raced: "the tuning doesnt work at all its hyper erratic", the dial snapping back to where it began.
   *  ★★ Attempt 2 — alternate: spectrum when open, audio otherwise (Stuart's own suggestion, and it reads
   *     right). It was worse, and the reason is a thing neither of us was looking at: VibeStreamService keeps
   *     `currentFreq`, set ONLY by sendTuneCommand, and it puts that frequency in the URL of every audio
   *     reconnect (VibeStreamService.kt — `"$s/ws?...&frequency=$currentFreq"`). Route the tune past the
   *     native side and its copy goes stale, so the next reconnect RE-TUNES THE SERVER BACKWARDS. With two
   *     apps connected, each holding a different stale value, the dial ping-ponged 96.5 ↔ 96.1 about three
   *     times a second with nobody touching either device, and both connection meters churned with it.
   *     Measured on the Pi 2 from a third socket, which is the only reason we know it was the clients.
   *
   *  ★ So: the native path owns the tune, because it owns the state that OUTLIVES the tune. The known cost
   *    is the one Stuart found this afternoon — with the audio socket down (muted, or the AirPods moving to
   *    another device) `ws?.send` swallows it and the server never hears. That is a real bug and it is still
   *    open; it is not fixed by giving the tune a second way out. Whatever fixes it has to keep
   *    `currentFreq` in step — that, not the socket, is what the reconnect reads. */
  private _routeTune(frequency: number, mode: string) {
    if (!(frequency > 0)) return;
    // ★★ V12 two servers: an UberSDR on the SECOND voice is tuned down that voice's own socket — the one that is playing
    //   it — and dualServer keeps the URL a reopen uses in step (the engine's own rule, the currentFreq note above).
    if (!this.isLocal && uberAuxSend(this.uuid, { type: 'tune', frequency, mode })) return;
    VibePowerModule?.sendTuneCommand(frequency, mode);
  }

  private _sendView(frequency: number, binBandwidth: number) {
    this.pendingView = { frequency, binBandwidth };
    this._mirrorView();
    const wait = this.lastSendAt + VIEW_SEND_MS - Date.now();
    if (wait <= 0) { this._flushView(); return; }
    if (!this.sendTimer) {
      this.sendTimer = setTimeout(() => { this.sendTimer = null; this._flushView(); }, wait);
    }
  }

  private adminSet = false;
  /** ★★ The server has DELIBERATELY turned us away (time up, cooldown). Terminal:
   *  the 3-second reconnect below is right for a dropped link and utterly wrong
   *  here — it would hammer a receiver that is telling us not to come back yet,
   *  which is exactly the reconnect war the shim's own comments warn about. Only
   *  a fresh user-initiated connect clears it. */
  private refused = false;
  /** ★ One re-registration per client for a socket refused before it opened — see ws.onclose. */
  private reRegisteredAfterRefusal = false;



  /** ★★★ HackRF One controls. Same shape — only the keys present are applied.
   *  ★★ amp and biast are OWNER-ONLY and the SERVER enforces that (adminGate in the
   *  hackrf_control handler), not this method: sending them without the admin unlock is refused
   *  and logged server-side. lna and vga are ordinary gain on sharedGate. The distinction the
   *  server draws is DAMAGE, not gain — a +14 dB amp in front of an unprotected 8-bit front end
   *  can destroy somebody else's radio, and a baseband stage cannot.
   *  ★ dB here, not tenths: these are the radio's own stage units (LNA 0-40 in 8s, VGA 0-62 in
   *  2s), unlike the single `gain` field which is tenths everywhere. */
  hackrfControl(o: { amp?: boolean; lna?: number; vga?: number; biast?: boolean }) {
    const m: Record<string, unknown> = { type: 'hackrf_control' };
    if (o.amp   !== undefined) m.amp   = o.amp ? 1 : 0;
    if (o.lna   !== undefined) m.lna   = o.lna;
    if (o.vga   !== undefined) m.vga   = o.vga;
    if (o.biast !== undefined) m.biast = o.biast ? 1 : 0;
    this._sendCtl(m);
  }

  /** SDRplay RSP controls. Same shape — only the keys present are applied. */
  /** ★ Ask the server to reset a FROZEN SDRplay gain API. Queued on the radio thread there, and
   *  gated like the gain controls — see rsp_agc_restart. Never automatic: the freeze is often
   *  inaudible and the reset costs everyone a moment of audio. */
  rspAgcRestart() { this.sendSpectrum({ type: 'rsp_agc_restart' }); }



  private _flushView() {
    const p = this.pendingView;
    if (!p) return;
    this.pendingView = null;
    // WS down (reconnecting): drop — the first config after reopening re-sends the predicted
    // view. ★ Remembered as a USER action, which is the one thing entitled to reach a shared dial.
    if (!this.spectrumWs || this.spectrumWs.readyState !== WebSocket.OPEN) {
      this.viewTouchedWhileDown = true;
      return;
    }
    this.lastSendAt = Date.now();
    // Server treats zoom and pan as one case; binBandwidth ≤ 0 = keep current.
    const msg: Record<string, unknown> = { type: 'zoom', frequency: p.frequency };
    if (p.binBandwidth > 0) msg.binBandwidth = p.binBandwidth;
    this.spectrumWs.send(JSON.stringify(msg));
    this.lastResubAt = Date.now();   // frames pause across this — not a bad link
    this._armSettle();
    this._mirrorView();
  }

  /** In flight = a send happened < VIEW_SETTLE_MS ago, or one is queued. */
  private _inFlight(): boolean {
    return this.settleTimer !== null || this.pendingView !== null;
  }

  /** ★ Native socket only: tell the native side the view state _emitSpectrum substitutes geometry from, so the
   *  waterfall gets the same geometry at arrival that this client gives the frame when it processes it. */
  private _mirrorView() {
    const ws = this.spectrumWs as unknown as { mirror?: (a: boolean, b: number, c: number, d: boolean) => void } | null;
    ws?.mirror?.(this._inFlight(), this.view.centerHz, this.view.binBandwidth, false);
  }

  /** ★ Native socket only: a frame the native side already decoded (bins in server order) — what _applyFull/_applyFullU8
   *  or a delta would have left in this.bins — then the unchanged _emitSpectrum. */
  private _applyNativeSpec(bins: Float32Array, frequency: number) {
    if (bins.length !== this.bins.length) {
      this.bins = new Float32Array(bins.length);
      this.status.binCount = bins.length;
    }
    this.bins.set(bins);
    this._emitSpectrum(frequency);
  }

  /** ★★★ 12-17 POTATO: a frame WITHOUT its bins (setWantBins(false)) — everything per frame runs as before (link timing,
   *  settle, the meters and squelch in onSpectrum), only the bins are not copied, half-swapped or handed on: the native
   *  engine already drew them. onSpectrum gets an EMPTY array; its readers that need bins ask for them first. */
  private _applyNativeLight(n: number, frequency: number) {
    if (n > 0 && this.bins.length !== n) {
      this.bins = new Float32Array(n);   // keeps this.bins.length = the frame's (trueBwHz, the view maths), allocated once
      this.status.binCount = n;
    }
    this._emitSpectrum(frequency, true);
  }

  /** ★★★ 12-17 whether frames should carry their bins (native socket only — the JS socket always has them). */
  setWantBins(want: boolean) {
    const ws = this.spectrumWs as unknown as { setWantBins?: (w: boolean) => void } | null;
    ws?.setWantBins?.(want);
  }

  private _armSettle() {
    if (this.settleTimer) clearTimeout(this.settleTimer);
    this.settleTimer = setTimeout(() => {
      this.settleTimer = null;
      if (this.destroyed) return;
      // Quiet — adopt the server's acked state (ladder-snapped) in one step.
      if (this.status.binBandwidth > 0) {
        this.view.centerHz     = this.status.centerHz;
        this.view.binBandwidth = this.status.binBandwidth;
      }
      this._mirrorView();   // ★ AFTER the adopt: the native side must see the settled view, not the one before it
      this.callbacks.onStatus({ ...this.status });
    }, VIEW_SETTLE_MS);
  }

  resetView() {
    if (!this.spectrumWs || this.spectrumWs.readyState !== WebSocket.OPEN) return;
    this.spectrumWs.send(JSON.stringify({ type: 'reset' }));
  }

  /**
   * Poll-rate divisor (set_rate, 1–8): the server polls radiod at 1/N rate so
   * spectrum frames arrive at 1/N — the idle battery saver. Ignored on shared
   * channels (hardcoded ÷3 server-side). Zoom/pan can migrate the session
   * shared↔private, which RESETS the divisor — so it is re-sent whenever a
   * config reports a binBandwidth change and on reconnect (skin app.js
   * onConfig parity).
   */
  /** Called when the view changes — frames pause across the re-subscription, and the controller
   *  must not read that as starvation. */
  noteResubscribe() { this.lastResubAt = Date.now(); }

  setRate(divisor: number) {
    this.rateDivisor = Math.max(1, Math.min(8, Math.round(divisor)));
    this._clearGaps(); // legit frame-rate change — don't read as stalls
    if (this.spectrumWs?.readyState !== WebSocket.OPEN) return;

    // ★★ ONE LEVER PER SERVER, NEVER TWO. The shim honours BOTH `set_rate`
    // (a frame-dropping divisor) and `fftRate` (the real rate) — so sending a
    // divisor to a VibeServer MULTIPLIES with whatever rate LinkManager has
    // already asked for, and nothing reconciles them:
    //
    //     rung 5 fps ÷ idle divisor 3 = 1.7 fps      (seen as "2 fps")
    //     Full 20 fps ÷ 3             = 6.7 fps      ("Full did nothing")
    //
    // On UberSDR the divisor IS the only lever, so the two agreed and this
    // stayed invisible for as long as VibeServer has existed. Express the
    // divisor as an fftRate instead, so a VibeServer only ever hears one.
    // ★★ ON VIBESERVER, setRate() DOES NOTHING. The rate has exactly ONE owner
    // here — LinkManager (and setPowersaveRate for idle) — and every attempt to
    // give it a second one has produced the same bug in a new place:
    //
    //   • the shim honours BOTH set_rate and fftRate, so the raw divisor
    //     multiplied the controller's rate           (fixed 276)
    //   • apply() divided the rung by rateDivisor, so the controller measured
    //     its own reduction as starvation             (fixed 277)
    //   • ws.onopen re-asserted a stale divisor       (fixed 284)
    //   • and HERE: dividing the ladder rate by a leftover rateDivisor sent
    //     HALF the rung — rung 2 → 5, rung 3 → 2.5 — so Auto crawled while Full
    //     (which goes through apply(), undivided) reached 20 on the SAME server
    //     seconds later. Stuart: "starting rung 2 but divided."
    //
    // ★ Keep the divisor recorded for UberSDR, but never let it reach a
    // VibeServer. One owner, no exceptions.
    this.sendRateLever();
  }
  /**
   * Powersave: drop to an ABSOLUTE frame rate, never a divisor.
   *
   * ★★ The idle saver used setRate(3) — a DIVISOR, which compounds with whatever
   * rung the controller had already chosen. ÷3 of 20 fps is a sensible 6.7; ÷3 of
   * the 5 fps floor is 1.7, and ÷3 of UberSDR's 3.3 emergency rung is 1. So the
   * worse the link already was, the harder powersave hit it — precisely backwards,
   * and how the waterfall ended up at 1 fps.
   *
   * ★ 5 fps is the established floor for a rate anyone CHOOSES (Stuart, on Low
   * Data: "the interpolation can hide 5; 3.3 is reserved for connection issues
   * only"). Powersave is chosen behaviour, so it gets the same floor — and it can
   * never make things worse than the rung it replaces.
   * ★ V12 (2026-10-30): the Waterfall Speed MINIMUM is a 2 fps choice, below this floor — the min() with the rung keeps
   *   it at 2 (powersave never raises a rate the listener lowered).
   */
  setPowersaveRate() {
    const target = Math.min(POWERSAVE_FPS, this.ladderFps > 0 ? this.ladderFps : POWERSAVE_FPS);
    if (this.spectrumWs?.readyState !== WebSocket.OPEN) return;
    /* ★ The FLOOR is shared policy and stays here; the LEVER is the one thing that differs, so
     *  it is the only part the subclass supplies. */
    this.sendPowersaveLever(target);
  }

  /** The fps of the rung LinkManager currently holds — the base an idle-saver
   *  divisor is applied to. Without it a divisor would have nothing to divide. */
  protected ladderFps = 0;
  protected rateDivisor = 1;   // ★ UberSDR's lever; a VibeServer pins it to 1
  private lastRateBinBw = 0;

  // NOTE (2026-06-12): set_audio_gate / set_squelch / set_dsp / set_nr_mode
  // are AUDIO-WS message types — the spectrum WS this client owns doesn't
  // know them. They now go through VibePowerModule.sendAudioCommand (native
  // socket); client NR/NR2/NB run natively in VibeDSP.swift.
  /* ★★★ AND THE NATIVE SIDE NOW REMEMBERS THEM — DO NOT ADD A JS RE-SEND ON RECONNECT.
   *  UberSDR keeps these in the session behind the audio socket, so every reopen (the native opus
   *  sample-rate flip cycle, the watchdog/revive, an engine restart, a network drop) started the
   *  listener back on the mode defaults while this client still showed their setting. The fix is in
   *  native, where the reopens happen and where JS cannot see them: VibePowerModule
   *  noteSessionCommand/replaySessionCommands and VibeStreamService's twin capture what was last
   *  sent, put bandwidth + min_snr on the reopen URL, and replay the rest on the first audio packet.
   *  ★★ JS re-sending on its own schedule would be a SECOND source of truth for socket state — the
   *     exact shape that made two stale copies of the tune fight over one dial (see _routeTune).
   *  ★ Untested against a live receiver as of 2026-09-22. */

  getStatus(): SDRStatus { return { ...this.status }; }

  /** Geometry for gesture math: predicted while zoom/pan requests are in
   *  flight, server truth once settled. NEVER re-base a gesture on
   *  getStatus() — its centerHz/binBandwidth are one RTT stale during
   *  interaction, which is how fast gestures used to land on old states. */
  getView(): SDRStatus {
    const s = { ...this.status };
    if (this.view.binBandwidth > 0) {
      s.centerHz     = this.view.centerHz;
      s.binBandwidth = this.view.binBandwidth;
      s.bwHz         = this.view.binBandwidth * s.binCount;
    }
    return s;
  }

  /** Stop spectrum display (app backgrounded). Native audio continues
   *  unaffected. The paused flag is CRITICAL: without it the onclose handler
   *  auto-reconnects 3s later and the whole spectrum pipeline runs behind the
   *  locked screen forever (background audio keeps JS alive — measured ~50%
   *  CPU locked). */
  private pausedByApp = false;
  pauseSpectrum() {
    this.pausedByApp = true;
    if (this.reconnectTimer) { clearTimeout(this.reconnectTimer); this.reconnectTimer = null; }
    if (this.sendTimer)      { clearTimeout(this.sendTimer);      this.sendTimer = null; }
    if (this.settleTimer)    { clearTimeout(this.settleTimer);    this.settleTimer = null; }
    // The watchdog must be inert while paused: a deliberately-closed socket is
    // not a starving one, and "paused" is a state the watch is told about.
    this._stopWatchdog();
    this._setReconnecting(false);
    this.pendingView = null;
    this.spectrumWs?.close();
    this.spectrumWs = null;
  }

  /** Resume spectrum display (app foregrounded). Always opens a FRESH socket:
   *  after a deep suspension (e.g. another audio app reaped our session) the old
   *  spectrumWs can be a stale/half-open object that never fired onclose, so the
   *  previous `!this.spectrumWs` guard would skip the reopen and leave the
   *  waterfall frozen. Callers sequence this AFTER the native audio revive so the
   *  spectrum subscribes to a session that exists again (see SDRScreen AppState). */
  resumeSpectrum() {
    this.pausedByApp = false;
    if (this.destroyed) return;
    if (this.spectrumWs) { try { this.spectrumWs.close(); } catch { /* already dead */ } this.spectrumWs = null; }
    this._openSpectrumWs();
  }

  destroy() {
    this.destroyed = true;
    this.stopLinkManager();
    if (this.reconnectTimer) { clearTimeout(this.reconnectTimer); this.reconnectTimer = null; }
    if (this.sendTimer)      { clearTimeout(this.sendTimer);      this.sendTimer = null; }
    if (this.settleTimer)    { clearTimeout(this.settleTimer);    this.settleTimer = null; }
    this._stopWatchdog();
    this._setReconnecting(false);
    this.pendingView = null;
    this.spectrumWs?.close();
    this.spectrumWs = null;
  }

  // ── Private ────────────────────────────────────────────────────────────────

  private dbg(msg: string) {
    if (__DEV__) console.warn('[UberSDR]', msg); // console is NOT free in release
    this.callbacks.onDbg?.(msg);
  }

  /** ★ Set on socket open; the first `config` decides whether to restore our view or adopt the
   *  server's. See _restoreViewOnConfig. */
  private viewRestorePending = false;
  /** ★ The user zoomed or panned while the socket was down — a USER action, so it is sent even
   *  to a shared dial once the socket is back. */
  private viewTouchedWhileDown = false;

  /** ★★★ ADOPT ON A SHARED DIAL, RESTORE ELSEWHERE — decided by the server's own `shared`, which
   *  arrives in this very message ("the decision and the fact that governs it must arrive
   *  together", local_sdr_shim.cpp). A per-listener radio resets our view on a new socket, so
   *  there we put it back exactly as onopen always did; a UberSDR sends no `shared` and keeps
   *  that behaviour too. */
  private _restoreViewOnConfig(msg: Record<string, unknown>) {
    if (!this.viewRestorePending) return;
    this.viewRestorePending = false;
    const touched = this.viewTouchedWhileDown;
    this.viewTouchedWhileDown = false;
    if (msg.shared === true && !touched) {
      this.dbg('shared dial — adopting the server\'s view, not restoring ours');
      return;
    }
    const ws = this.spectrumWs;
    if (!ws || ws.readyState !== WebSocket.OPEN) return;
    ws.send(JSON.stringify({
      type:         'zoom',
      frequency:    Math.round(this.view.centerHz || this.status.centerHz || this.status.frequency),
      binBandwidth: this.view.binBandwidth || this.status.binBandwidth || 100,
    }));
  }


  /** The tune we connected FOR, when it came from memory rather than from the server. Re-sent once
   *  the server has told us where it actually put us; cleared the moment it is honoured. */
  private wantTune: { frequency: number; mode: SDRMode } | null = null;
  /** When this client last tuned itself — so the server's echo of our own tune is not mistaken
   *  for another listener moving a shared dial. */
  private lastLocalTuneAt = 0;

  /** Re-run the preflight for THIS session id. Public because the fault it cures is detected by
   *  the NATIVE audio watchdog, which can reopen a socket but cannot POST — see onSessionRegistered
   *  and the VibeAudioStuck event. Proven against a live server: a session that was refused
   *  recovers on the same id the moment it is registered. */
  async reregisterSession(): Promise<void> {
    await this._checkConnection();
  }

  private async _checkConnection() {
    this.dbg('POST /connection uuid=' + this.uuid.slice(0, 8));
    // ★★ THE ID GOES IN THE QUERY STRING TOO, not just the body. VibeServer's
    // /connection preflight only ever sees the REQUEST LINE, so an id sent only
    // in the body is invisible to it — and its occupancy check then could not
    // tell the caller apart from anyone else. Result: once this client's own
    // AUDIO socket had claimed the occupant slot, its own preflight answered
    // "in-use" and the spectrum never opened. Audio playing while the app says
    // the server is busy is the signature. The body is kept for older servers.
    // ★★★ THE ADMIN CREDENTIAL RIDES THE PREFLIGHT TOO. It was on both WebSocket URLs and not on
    //     this one — and this one runs FIRST and can stop everything: an owner holding the password
    //     was told "Connection check failed: in-use" and never opened a socket, so the ticket, the
    //     eviction and the whole handshake path never got the chance to run. Three fixes at layers
    //     below this one were all correct and all invisible, because the journey ended here
    //     (Stuart, 2026-08-15).
    // ★★ adminSuffix already carries its own leading '&' (setAdminAuth normalises it), so it is
    //    appended raw — the same string, in the same shape, as the sockets use.
    const resp = await fetch(
      `${this.baseUrl}/connection?user_session_id=${encodeURIComponent(this.uuid)}&proto=${APP_PROTO}`
      + this.adminSuffix, {
      method: 'POST',
      headers: {
        'Content-Type':   'application/json',
        'User-Agent':     USER_AGENT,   // ★ was a hardcoded 'VibeSDR/2.0' long after v2
        'X-Requested-With': 'VibeSDR',
      },
      // password = bypass auth: rate-limited/blocked IPs get through with it
      // (server validates it in this body BEFORE any WS can open)
      body: JSON.stringify({
        user_session_id: this.uuid,
        ...(this.password ? { password: this.password } : {}),
      }),
    });
    if (!resp.ok) {
      /* ★★★ THE SERVER SAYS WHY, IN THE BODY, ON EVERY REFUSAL — AND WE THREW IT AWAY (2026-09-22).
       *  UberSDR answers a refusal with a non-2xx carrying {allowed:false, reason} (main.go
       *  3836-4053): 403 = wrong bypass password / this receiver needs one / IP or client banned,
       *  429 = rate or daily limit, 410 = "your session has been terminated", 503 = full, overall
       *  or per IP. This read the RAW BODY, so the listener was shown JSON in a "Connection Error"
       *  box with an "Enter Password" button that could not help — and the screen had to guess the
       *  case by pattern-matching the text.
       *  ★★ So: parse it whatever the status, and lead with the STATUS so the screen can branch on
       *     the case rather than on prose that may be worded anything at all. */
      const text = await resp.text().catch(() => '');
      let reason = '';
      try { reason = String((JSON.parse(text) as { reason?: string })?.reason ?? ''); } catch {}
      if (!reason) reason = text.slice(0, 120);
      throw new Error(`HTTP ${resp.status}: ${reason}`);
    }
    // ★★★ THE SERVER TELLS US ITS WHOLE POLICY HERE AND WE USED TO PARSE TWO FIELDS.
    // Measured against WESSEX 2026-07-31 — a single POST returns:
    //   session_timeout 240   IDLE limit, SECONDS. Their own client warns at (timeout − 30) and
    //                         allows 30 s to answer, so 210 s idle → dialog → drop at 240 s.
    //   max_session_time 14400  the four-hour cap — this is the countdown ALREADY on screen,
    //                         which reaches us as sessionSecsLeft on session_warning. Not new.
    //   daily_time_used_secs / daily_time_remaining_secs   a per-IP daily quota (−1 = unlimited).
    //
    // ★★ THREE TRAPS IN THE SEMANTICS:
    //  1. These are PER-IP, not per-server — read fresh on every connection, never cache across
    //     servers or assume constant. A receiver may be generous to a known user and strict with a
    //     stranger.
    //  2. `0` MEANS NO TIMEOUT and is a VALID value, not a missing one. Their client uses nullish
    //     coalescing precisely to avoid treating 0 as absent, and defaults to 300 only when the
    //     field is genuinely absent. Getting this backwards puts a countdown on a server that has
    //     none.
    //  3. The policy is returned EVEN WHEN allowed IS FALSE — so a refusal still carries the terms.
    const json = await resp.json() as {
      allowed: boolean; reason?: string;
      session_timeout?: number; max_session_time?: number;
      daily_time_used_secs?: number; daily_time_remaining_secs?: number;
    };
    this.idlePolicy = {
      // undefined ⇒ absent ⇒ their documented default of 300. 0 ⇒ genuinely no idle limit.
      idleSecs:      typeof json.session_timeout === 'number' ? json.session_timeout : 300,
      maxSessionSecs: Number(json.max_session_time) || 0,
      dailyUsedSecs:  typeof json.daily_time_used_secs === 'number' ? json.daily_time_used_secs : -1,
      dailyLeftSecs:  typeof json.daily_time_remaining_secs === 'number' ? json.daily_time_remaining_secs : -1,
    };
    this.dbg(`/connection → allowed=${json.allowed} reason=${json.reason ?? 'ok'} `
           + `idle=${this.idlePolicy.idleSecs}s maxSession=${this.idlePolicy.maxSessionSecs}s `
           + `dailyLeft=${this.idlePolicy.dailyLeftSecs}s`);
    this.callbacks.onIdlePolicy?.({ ...this.idlePolicy });
    /* ★★★ TOO OLD FOR THIS SERVER (BRIEF-v11 §6). The server has said so BEFORE any socket, with
     *  a reason this app understands, so the user gets an instruction rather than "Connection
     *  lost" — the failure a store user hit for a month (xavxx, 2026-09-17). `updateAppWebUrl` is
     *  the receiver's own web client, offered as the way to listen meanwhile. */
    if (!json.allowed && json.reason === 'update-app') {
      const rel = typeof (json as any).webUrl === 'string' ? String((json as any).webUrl) : '/';
      this.updateAppWebUrl = /^https?:/.test(rel) ? rel : this.baseUrl.replace(/\/+$/, '') + rel;
      throw new Error(UPDATE_APP_MESSAGE);
    }
    if (!json.allowed && json.reason === 'battery-paused') {
      const lv = (json as any).level, ra = (json as any).resumeAt;
      throw new Error(`The server is in a low power state to protect its battery (${lv}%). It comes back once the battery is above ${ra}%.`);
    }
    if (!json.allowed) throw new Error(json.reason ?? 'Server rejected connection');
    // ★★★ ONLY NOW MAY THE AUDIO SOCKET OPEN. Proved against a live UberSDR (2026-08-18): a WS
    //     carrying a session id this POST has not registered gets a 101 and 213 bytes — the
    //     handshake and nothing else — while the identical id, POSTed first, streams 28 KB in the
    //     same five seconds. The server never says why; the phone reports POSIX 53 and the user
    //     hears silence over a working waterfall.
    this.callbacks.onSessionRegistered?.();
  }

  private _wsUrl(path: string): string {
    const url = this.baseUrl.replace(/^http/, 'ws');
    return `${url}${path}`;
  }

  /** The full spectrum WS URL (incl. PIN/password suffix) so NATIVE can open its own
   *  socket when the phone locks — same URL this client uses in _openSpectrumWs. Handed to
   *  VibeWatchModule.startWatchSpectrum so the native forwarder never re-implements auth. */
  watchSpectrumUrl(): string {
    return this._wsUrl(`/ws/user-spectrum?user_session_id=${this.uuid}&mode=binary8${this._binsSuffix()}${this._pwSuffix()}${this.authSuffix}${this.adminSuffix}${CLIENT_Q}`);
  }

  /** ★★★ THE VIEW GOES ON THE URL, AS THE REFERENCE CLIENT'S DOES (2026-09-22 audit). UberSDR reads
   *  `frequency` and `bin_bandwidth` from the query and opens the session on them
   *  (user_spectrum_websocket.go:184-196); spectrum-display.js sends both. We sent neither, so every
   *  reconnect opened on the shared default view and then jumped when our zoom arrived a round trip
   *  later — visible, and it left the rate divisor ignored until that config.
   *  ★ Only when we have one to state: a first connect with no view yet says nothing and takes the
   *    server's own default, exactly as before. */
  private _viewSuffix(): string {
    const hz = Math.round(this.view.centerHz || 0);
    const bb = this.view.binBandwidth || 0;
    if (!(hz > 0) || !(bb > 0)) return '';
    return `&frequency=${hz}&bin_bandwidth=${bb}`;
  }

  private _openSpectrumWs() {
    if (this.destroyed) return;

    const url = this._wsUrl(`/ws/user-spectrum?user_session_id=${this.uuid}&mode=binary8${this._binsSuffix()}${this._pwSuffix()}${this.authSuffix}${this.adminSuffix}${this._viewSuffix()}${CLIENT_Q}`);
    // ★★★ SAY WHO WE ARE ON THE SOCKET. The server's connection log records the User-Agent of the
    //     WS upgrade, and React Native's WebSocket sends none by default — so every app session
    //     appeared in the owner's log as "—", indistinguishable from a bot or a bare script, while
    //     browsers listed themselves in full (Stuart, 2026-08-13: "app also not reporting as
    //     VibeSDR or VibeSDR Jr either"). An owner deciding whether to BLOCK an address is exactly
    //     the person who needs to know it is our own app.
    // ★★ RN's third argument takes headers on both platforms. The /connection POST has always sent
    //    this header — the sockets, which are what the log actually records, never did.
    // ★ Cast: React Native's WebSocket takes a third `options` argument (headers, per-socket),
    //   which the DOM lib's type does not describe. The runtime honours it on both platforms.
    // ★★★ ANDROID: THE SPECTRUM SOCKET IS RECEIVED NATIVELY (services/nativeSpecSocket.ts, docs/NATIVE-SPECTRUM-ENGINE.md).
    //     Same URL, same User-Agent, same handshake (VibeSpecSocketModule.kt mirrors RN's); frames reach the waterfall
    //     engine at arrival instead of when the JS thread is free, and every message still comes here, in order.
    const nativeSock = nativeSpecSocketAvailable();
    const ws  = nativeSock
      ? (new NativeSpecSocket(url, undefined, { headers: { 'User-Agent': USER_AGENT } }, false) as unknown as WebSocket)
      : new (WebSocket as unknown as {
          new (u: string, p: undefined, o: { headers: Record<string, string> }): WebSocket;
        })(url, undefined, { headers: { 'User-Agent': USER_AGENT } });
    ws.binaryType = 'arraybuffer';
    this.spectrumWs = ws;
    if (this.frameGate) (ws as unknown as { setGate?: (g: boolean) => void }).setGate?.(true);   // ★ 12-17 every socket
    gateDiag({ uber: true, opened: true, frameGateAtOpen: this.frameGate, wsKind: typeof (ws as unknown as { setGate?: unknown }).setGate === 'function' ? 'native' : 'plain',
               gatedAfter: !!(ws as unknown as { isGated?: boolean }).isGated });

    // Per-socket, NOT per-client: lastFrameAt carries across reopens, so it can't
    // answer "has THIS socket ever delivered anything?" — which is the question
    // that catches a reopen into a reaped session.
    this.wsOpenedAt      = Date.now();
    this.framesThisSocket = 0;
    this.pingSentAt      = 0;
    this._armWatchdog();

    let specMsgCount = 0;
    /** ★ Did THIS socket ever open? See ws.onclose: never opening is a refusal, not a drop. */
    let wasEverOpen = false;
    ws.onopen = () => {
      wasEverOpen = true;
      this.reRegisteredAfterRefusal = false;   // ★ a working socket clears the one-shot — see onclose
      if (this.destroyed) { ws.close(); return; }
      this.dbg('Spectrum WS open');
      this.callbacks.onConnect();
      /* ★★★ THE VIEW IS NOT RESTORED HERE ANY MORE — IT WAITS FOR THE SERVER'S FIRST `config`
       *     (2026-09-22). This sent our own zoom the instant the socket opened, before we could
       *     know whether the dial is shared — so a joiner imposed its default full-span view on
       *     a room that already had one, and on an RTL that walks the IF filter open and resets
       *     the AGC: the blip Stuart heard when a second user connected. Stuart's contract: "the
       *     server should say hey we are zoomed into this level ... and the joining client should
       *     be like OK setting myself to that." See _restoreViewOnConfig. */
      this.viewRestorePending = true;
      // ★★ NO RAW DIVISOR RE-ASSERT HERE. This used to send `set_rate` directly on
      // every socket open, which was wrong twice over:
      //
      //   1. It BYPASSED setRate(), the one place that knows a VibeServer speaks
      //      `fftRate`, so an UberSDR divisor was stacked on the VibeServer rate:
      //      rung 2 (10 fps) ÷ a stale divisor 2 = 5, the controller then read 5
      //      against an expected 10, degraded, and rung 3 ÷ 2 gave ~3 fps.
      //   2. It could not be fixed by testing `isVibeServer` HERE, because hwinfo
      //      is a message and has not arrived yet at onopen — the same race that
      //      put the controller on the wrong ladder.
      //
      // It is also redundant: LinkManager.reassert() below re-applies the rung
      // through the backend-correct lever. ★ One owner for the rate, always.
      // Adaptive rate control. On a RECONNECT the server is back at its default, so re-assert
      // whatever rung we had settled on rather than silently jumping back to full rate.
      this.startLinkManager();
      this.link?.reassert();
    };

    ws.onmessage = (e) => {
      specMsgCount++;
      if (specMsgCount <= 3) {
        this.dbg(`SpecMsg#${specMsgCount} binary=${e.data instanceof ArrayBuffer} len=${e.data instanceof ArrayBuffer ? e.data.byteLength : (e.data as string).length}`);
      }
      /* ★★★ ONE BAD MESSAGE COSTS ONE MESSAGE. The text branch used to be `catch {}` — a bad RDS
       *  packet vanished uncounted — and the binary branch was not guarded at all, so a truncated
       *  frame threw out of onmessage. Now each message is parsed and dispatched under its own
       *  guard (services/faultLog.ts): dropped, counted per type, logged rate-limited, and listed
       *  in Diagnostics. The socket, the audio and every other type carry on. */
      if (e.data instanceof ArrayBuffer) {
        this.specBytes += e.data.byteLength;   // for the connection-meter data-rate readout
        const buf = e.data;
        guard('uber-spec', 'binary', () => this._parseBinaryFrame(buf), `len=${buf.byteLength}`);
      } else if (typeof e.data === 'string') {
        guardJson('uber-spec', e.data, (msg) => this._handleSpectrumMessage(msg));
      } else {
        noteFault('uber-spec', 'unknown-frame', new Error('neither text nor ArrayBuffer'), typeof e.data);
      }
    };

    if (nativeSock) {
      const nws = ws as unknown as NativeSpecSocket;
      // A spectrum frame, decoded natively (the waterfall already has it). Counted and applied exactly as
      // _parseBinaryFrame → _apply* would have, then the unchanged _emitSpectrum: meters, squelch, link, settle.
      nws.onspec = (bins, freq, wireBytes, arrivedAt, _binHz, n) => {
        specMsgCount++;
        this.specBytes += wireBytes;
        this.nativeFrameAt = arrivedAt;   // the gap history times ARRIVALS, not when JS got round to it
        guard('uber-spec', 'binary', () => (bins ? this._applyNativeSpec(bins, freq) : this._applyNativeLight(n, freq)), `len=${wireBytes}`);
        this.nativeFrameAt = 0;
      };
      nws.ondrained = () => this._mirrorView();
    }

    // Ping doubles as the RTT probe for link quality (server excludes pings
    // from rate limiting, so 5s cadence is safe). One outstanding ping at a
    // time — pong handler computes RTT + jitter EMAs.
    //
    // pingSentAt is the timestamp of the OLDEST UNANSWERED ping, not of the last
    // ping sent. It used to be overwritten on every cycle, which meant it was
    // always fresh even when no pong had come back for minutes — so it could
    // measure an RTT but could never detect a link that had stopped answering at
    // all. Leaving it alone until a pong clears it turns it into the watchdog's
    // primary death signal, at no extra traffic.
    const ping = setInterval(() => {
      if (ws.readyState === WebSocket.OPEN) {
        if (this.pingSentAt === 0) this.pingSentAt = Date.now();
        ws.send(JSON.stringify({ type: 'ping' }));
      } else clearInterval(ping);
    }, 5_000);

    const qual = setInterval(() => {
      if (ws.readyState !== WebSocket.OPEN) { clearInterval(qual); return; }
      this._evalLink();
    }, 1_000);

    ws.onclose = (e) => {
      clearInterval(ping);
      clearInterval(qual);
      this.dbg('Spectrum WS closed code=' + e.code);
      /* ★★★ A REPLACED SOCKET'S CLOSE IS NOT OUR CLOSE (Kiko, 2026-10-03: pull the server's power, it reboots,
       *  the app reconnects and plays — then "Connection lost" pops up over the working stream). A dead peer sends
       *  no FIN, so the watchdog replaces the socket (forceResubscribe closes it and nulls spectrumWs), but the old
       *  socket's close cannot complete its handshake and is only REPORTED seconds later, after the new socket is up.
       *  It then marked the session disconnected, armed the 3 s card and scheduled a second reopen. Only the
       *  current socket may speak for the link. */
      if (ws !== this.spectrumWs) { this.dbg('replaced spectrum socket closed — ignored'); return; }
      /* ★★★ A SOCKET THAT NEVER OPENED IS A REFUSAL, NOT A DROPPED LINK (2026-09-22 audit).
       *  UberSDR turns the spectrum socket away BEFORE the upgrade when the session is no longer
       *  registered — HTTP 400, and the registration is dropped after five minutes with no socket
       *  (user_spectrum_websocket.go:229-233, session.go:2568-2585) — or 403 when kicked or banned
       *  (:221-227). Every attempt also counts against the per-IP connection limit (:203).
       *  ★★ Nothing here noticed: `deadReopens` is only counted for a socket that DID open, so the
       *     re-registration path was unreachable and this retried every 3 s for ever, hammering a
       *     server that had already said no. Re-register once, then give up and say so.
       *  ★ `wasEverOpen` is per socket: a link that dropped after working is an ordinary reconnect
       *    and must keep its old behaviour. */
      if (!wasEverOpen && !this.destroyed && !this.pausedByApp) {
        if (!this.reRegisteredAfterRefusal) {
          this.reRegisteredAfterRefusal = true;
          this.dbg('spectrum socket refused before it opened — re-registering the session');
          this._checkConnection()
            .then(() => { if (!this.destroyed) this._openSpectrumWs(); })
            .catch((err: unknown) => {
              this.refused = true;   // ★ terminal: the server has told us why, twice over
              this.callbacks.onError?.(err instanceof Error ? err.message : String(err));
            });
          return;
        }
        this.refused = true;
        this.callbacks.onError?.('This receiver refused the connection.');
        return;
      }
      this.lastReconnectAt = Date.now();
      this._clearGaps();
      this.rttHist.length = 0;   // ★ a new socket, a new path — old pings describe the last one
      this._evalLink(); // → 0 (down) immediately
      if (!this.destroyed && !this.pausedByApp) {
        this.callbacks.onDisconnect();
        this._scheduleReconnect();
      }
    };

    // Transient socket errors are NOT user-facing: onclose follows and
    // _scheduleReconnect recovers silently (Android's socket stack fires
    // onerror on any hiccup — surfacing it alert-booted users to the
    // instance picker while the session was actually fine; the link bars
    // already show degradation).
    ws.onerror = () => this.dbg('Spectrum WS error (reconnect handles it)');
  }

  private _parseBinaryFrame(buf: ArrayBuffer) {
    const view  = new DataView(buf);
    const bytes = new Uint8Array(buf);

    // JSON control messages (type:"config" etc.) arrive as BINARY frames of
    // gzipped JSON (server writeJSONCompressed) — NOT text frames. The web
    // client does the same gzip-magic sniff before DecompressionStream.
    if (bytes.length >= 2 && bytes[0] === 0x1f && bytes[1] === 0x8b) {
      // ★ Inflate and parse under one guard, dispatch under the message's own type — so a corrupt
      //   gzip frame and a handler that chokes on a well-formed message are counted as what they are.
      let msg: Record<string, unknown> | null = null;
      if (!guard('uber-spec', 'gzip-json', () => {
        msg = JSON.parse(ungzipToStringCapped(bytes)) as Record<string, unknown>;
      }, `len=${bytes.length}`)) return;
      const m = msg as Record<string, unknown> | null;
      if (!m || typeof m !== 'object') { noteFault('uber-spec', 'gzip-json', new Error('not an object')); return; }
      guard('uber-spec', msgKind(m), () => this._handleSpectrumMessage(m));
      return;
    }

    if (buf.byteLength < 22) {
      noteFault('uber-spec', 'short-frame', new Error('frame too short'), `len=${buf.byteLength}`);
      return;
    }

    const magic = view.getUint32(0, true);
    if (magic !== SPEC_MAGIC) {
      const why = 'bad magic: 0x' + magic.toString(16) + ' expected 0x' + SPEC_MAGIC.toString(16) +
        ' bytes=' + Array.from(bytes.slice(0,4)).map(b=>b.toString(16)).join(',');
      this.dbg(why);
      // ★ dbg() goes nowhere in a release build — count it where Diagnostics can see it.
      noteFault('uber-spec', 'bad-magic', new Error(why), `len=${buf.byteLength}`);
      return;
    }

    const flags     = bytes[5];
    const freqLo    = view.getUint32(14, true);
    const freqHi    = view.getUint32(18, true);
    const frequency = freqLo + freqHi * 0x100000000;

    /* ★ NO COPY FOR THE COMMON FRAME. binary8 full frames are the steady state (every frame on a
     *  VibeServer at 1024–4096 bins); slicing the body allocated a fresh 1–4 KB ArrayBuffer per
     *  frame for a view that can index the original at an offset. Float32 bodies still need the
     *  copy: offset 22 is not 4-byte aligned and a Float32Array view would throw. */
    /* ★★ A FULL FRAME WITH NO BINS WOULD RESIZE THE SPECTRUM TO NOTHING — a header-only frame (a
     *  truncation exactly at the header) must be dropped, not applied, or one bad frame blanks the
     *  display until the next full one. Likewise a float body that is not a whole number of floats. */
    if ((flags === FLAG_FULL_U8 || flags === FLAG_FULL_F32) && buf.byteLength === 22) {
      noteFault('uber-spec', 'empty-frame', new Error('full frame with no bins'), `flags=${flags}`);
      return;
    }
    if (flags === FLAG_FULL_U8) { this._applyFullU8(new Uint8Array(buf, 22), frequency); return; }
    const body = buf.slice(22);
    if (flags === FLAG_FULL_F32) {
      if (body.byteLength % 4) {
        noteFault('uber-spec', 'short-frame', new Error('float body not a multiple of 4'), `len=${buf.byteLength}`);
        return;
      }
      this._applyFull(new Float32Array(body), frequency);
    }
    else if (flags === FLAG_DELTA_F32) { this._applyDeltaF32(body, frequency); }
    else if (flags === FLAG_DELTA_U8)  { this._applyDeltaU8(body, frequency); }
    else noteFault('uber-spec', 'unknown-flags', new Error('unknown spectrum frame flags'), `flags=${flags}`);
  }

  private _applyFull(floats: Float32Array, frequency: number) {
    if (floats.length !== this.bins.length) {
      this.bins = new Float32Array(floats.length);
      this.status.binCount = floats.length;
    }
    this.bins.set(floats);
    this._emitSpectrum(frequency);
  }

  private _applyDeltaF32(body: ArrayBuffer, frequency: number) {
    const view = new DataView(body);
    if (body.byteLength < 2) return;
    // ★ Same guard as _applyDeltaU8 — see the note there.
    if (this.bins.length === 0 && this.status.binCount > 0) {
      this.bins = new Float32Array(this.status.binCount);
    }
    const changeCount = view.getUint16(0, true);
    let offset = 2;
    for (let i = 0; i < changeCount; i++) {
      if (offset + 6 > body.byteLength) break;
      const idx = view.getUint16(offset, true);
      const val = view.getFloat32(offset + 2, true);
      offset += 6;
      if (idx < this.bins.length) this.bins[idx] = val;
    }
    this._emitSpectrum(frequency);
  }

  private _applyFullU8(u8: Uint8Array, frequency: number) {
    if (u8.length !== this.bins.length) {
      this.bins = new Float32Array(u8.length);
      this.status.binCount = u8.length;
    }
    for (let i = 0; i < u8.length; i++) {
      this.bins[i] = u8[i] + U8_DBFS_OFFSET; // dBFS = uint8 - 256
    }
    this._emitSpectrum(frequency);
  }

  private _applyDeltaU8(body: ArrayBuffer, frequency: number) {
    const view  = new DataView(body);
    if (body.byteLength < 2) return;
    // ★★★ A DELTA CANNOT CREATE THE ARRAY IT WRITES INTO, and this server sends NOTHING ELSE.
    //     UberSDR's current encoder emits only `flags 0x04` — a capture of a live feed is deltas
    //     from first frame to last. The write below is bounds-checked against `this.bins`, so an
    //     unsized array discards every sample in silence: frames counted, fps healthy, socket
    //     green, waterfall BLACK. That is exactly what it did to Jr, whose port of this decoder
    //     omitted the config sizing below (2026-08-18) — the phone was saved by having it.
    // ★★ So do not rely on the config having arrived FIRST either. It normally does, and on a
    //    reconnect where the server does not re-send it, "normally" is the whole bug.
    if (this.bins.length === 0 && this.status.binCount > 0) {
      this.bins = new Float32Array(this.status.binCount);
    }
    const changeCount = view.getUint16(0, true);
    let offset = 2;
    for (let i = 0; i < changeCount; i++) {
      if (offset + 3 > body.byteLength) break;
      const idx = view.getUint16(offset, true);
      const val = view.getUint8(offset + 2);
      offset += 3;
      if (idx < this.bins.length) this.bins[idx] = val + U8_DBFS_OFFSET; // dBFS = uint8 - 256
    }
    this._emitSpectrum(frequency);
  }

  private unwrapped: Float32Array = new Float32Array(0);

  // ── Link quality state ──────────────────────────────────────────────────
  private gapHist: number[] = [];   // recent frame inter-arrival gaps (ms)

  // ── Adaptive link management (ported policy — see services/linkManager.ts) ──────────────────
  /** Only the VibeServer shim sends `hwinfo`, so its arrival is an honest signal of which rate
   *  lever this server speaks: VibeServer takes `fftRate` in fps, UberSDR takes a `set_rate`
   *  divisor. Everything else about the controller is identical. */
  /** Per-IP, per-connection — never cached across servers. See _checkConnection. */
  private idlePolicy: IdlePolicy = { idleSecs: 300, maxSessionSecs: 0, dailyUsedSecs: -1, dailyLeftSecs: -1 };
  /** The receiver's terms as last read. Undefined fields never happen — see the defaults above. */
  getIdlePolicy(): IdlePolicy { return { ...this.idlePolicy }; }


  /**
   * Tell the client it is talking to a VibeServer BEFORE the socket opens.
   *
   * ★★ THE LADDER RACE, KILLED AT SOURCE. `isVibeServer` used to be set only when
   * `hwinfo` ARRIVED — but hwinfo is a MESSAGE, so it cannot land before
   * ws.onopen, where startLinkManager() picks the ladder. The controller was
   * therefore ALWAYS built on LADDERS.ubersdr [10, 5, 3.3] and asked a 20 fps
   * VibeServer for 5 then 3.3 — "connects at 5, drops to 3", with no 3 anywhere
   * on VibeServer's own [20/10/5]. Rebuilding the controller when hwinfo landed
   * was a patch over the race and did not always fire.
   *
   * ★ The app KNOWS which backend it dialled before it dials it. Deciding a
   * backend-specific policy from state that arrives later is the bug; taking it
   * from the caller, who has known all along, is the fix.
   */
  /** ★ Read-only: is the far end a VibeServer? Clients use it to decide whether to OFFER a
   *  VibeServer-only control at all. ★ Advertised is not the same as supported — a button
   *  that does nothing on an UberSDR reads as "this feature is broken", which is worse than
   *  not showing it (the lesson from the keyboard hints). */
  private link: LinkManager | null = null;
  private specFrames = 0;              // frames counted in the current 1s window
  /** The native socket's ARRIVAL time of the frame being emitted (epoch ms), else 0. */
  private nativeFrameAt = 0;
  private specBytes  = 0;              // spectrum bytes in the current 1s window (audio is native)
  private linkTimer: ReturnType<typeof setInterval> | null = null;
  private serverMaxFps = 0;            // the owner's ceiling, once hwinfo tells us

  /** Which ladder the live controller was built for, so a late `hwinfo` can
   *  rebuild it against the right one. */

  private startLinkManager() {
    if (this.linkTimer) return;
    const mode = (this.linkMode ?? 'adaptive') as LinkMode;
    this.link = new LinkManager({
      ladder: this.ladderFor(),
      // ★★ DATA LOW = the 5 fps floor on every backend (wfSpeedCap.ts DATA_FLOOR_FPS — VibeServer's rung 3, UberSDR's 2;
      //    VibeServer's Low Data was its 10 fps rung 2 until 2026-10-30). Nothing below it: AUTO's floor is the same.
      lowDataRung: lowDataRungFor(this.ladderFor()),
      mode,
      userCapFps: this._wfLinkCap,  // a generic ceiling (0 = none) — since 2026-10-30 no speed key sets it (display only)
      apply: (_rung, fps) => {
        // UberSDR: a set_rate DIVISOR off the full rate (fftRate is VibeServer's lever). From the rung's FPS, not its
        // index: under LOW the ladder is [5, 3.3], where rung 1 is 5 fps = divisor 2; under MINIMUM [2] = divisor 5 (src/assets/wfSpeedCap.ts).
        this.setRate(uberDivisorFor(this.ladderFor()[0], fps));
      },
    });
    if (this.serverMaxFps > 0) this.link.applyServerCeiling(this.serverMaxFps);
    this.linkTimer = setInterval(() => {
      let fps = this.specFrames;
      this.specFrames = 0;
      let kbps = this.specBytes / 1024;   // spectrum only — the phone's audio bytes are native
      this.specBytes = 0;
      /* ★★★ ON THE NATIVE SOCKET, COUNT WHERE THE FRAMES ARRIVE, over the time actually covered. Counted here they
       *  measured the JS THREAD: a rotation froze it for 1-2 s on the XCover 4s, this tick saw a "starved" second, the
       *  controller stepped a rung down (and needs 20 s of health to climb back), and the bars sat at 2 of 3 on a
       *  perfectly healthy network — "if i do too many rotations the connection meter drops" (Stuart, 2026-10-12). */
      const nc = (this.spectrumWs as unknown as { takeCounts?: () => { frames: number; bytes: number; ms: number } | undefined } | null)
        ?.takeCounts?.();
      if (nc && nc.ms > 0) {
        fps = Math.round(nc.frames * 1000 / nc.ms);
        kbps = nc.bytes / 1024 * 1000 / nc.ms;
      }
      const live = this.spectrumWs?.readyState === WebSocket.OPEN;
      // `settled` guards a tune/zoom re-subscription, where frames legitimately pause — reading
      // that as a bad link would throttle every time the user moved the dial.
      // PAUSED during idle powersave: the idle saver owns the rate then (setRate(IDLE_DIVISOR)), and a
      // running controller would re-assert its own rung every second and win the fight — powersave pill
      // showing while the wire held 10fps (Stuart 2026-07-24). Skip the tick's rate control while
      // paused; still emit the meter so the readout tracks the real idle rate.
      if (!this.linkPaused) this.link?.tick(fps, !!live, Date.now() - this.lastResubAt > 1500);
      if (this.link) this.callbacks.onLinkRate?.(this.link.adaptiveRung, this.link.settling, fps, kbps);
    }, 1000);
  }

  private stopLinkManager() {
    if (this.linkTimer) { clearInterval(this.linkTimer); this.linkTimer = null; }
    this.link = null;
  }

  /** Idle powersave freezes the adaptive/pinned controller so it stops fighting the idle saver's
   *  directly-set rate. The saver calls setRate() itself; this just stops the controller re-asserting. */
  private linkPaused = false;
  setLinkPaused(p: boolean) { this.linkPaused = p; }

  /** ★★★ COMING OUT OF POWERSAVE, THE RATE HAS TO BE ASKED FOR AGAIN.
   *
   *  Powersave goes DOWN with an absolute `fftRate: 5` (setPowersaveRate) and the wake path came
   *  back UP with setRate() — which on a VibeServer returns without sending anything, by design:
   *  "one lever per server, never two". So the pill disappeared, the controller was un-paused, and
   *  the server sat at 5 fps with nothing left to tell it otherwise. Stuart: "any interaction which
   *  got rid of the powersave message didnt restore 10fps only opening the advanced rds box did" —
   *  and that box only worked by accident, because it provokes an hwinfo that rebuilds the ladder
   *  and calls forceApply() on the way past.
   *
   *  ★★ forceApply, NOT reassert. reassert() deliberately does nothing on rung 1, which is exactly
   *     where a healthy link sits — so the one state that most needed restoring was the one state
   *     it skipped.
   *  ★ The controller is the rate's single owner (see setRate's note); this hands it back rather
   *    than introducing a second way to set the rate, which is what caused every bug in that list. */
  resumeRate() { this.link?.forceApply(); }

  /** When the view last changed — frames pause across a re-subscription. */
  private lastResubAt = 0;
  /** User preference, set by the app (Auto / Full rate / Low data). A setter so changing it LIVE also
   *  reconfigures the running controller — otherwise the LinkManager's own `mode` stays frozen at
   *  whatever it was constructed with and the toggle is ignored (Low Data held 10fps, 2026-07-24). */
  private _linkMode: LinkMode = 'adaptive';
  get linkMode(): LinkMode { return this._linkMode; }
  set linkMode(m: LinkMode) { this._linkMode = m; this.link?.setMode(m); }
  /** ★ V12 a listener ceiling in fps (0 = none — nothing sets it since 2026-10-30: the speed keys are display only) on the link
   *  controller, so the SERVER sends fewer frames. A setter for the same reason as linkMode — it reconfigures the
   *  running controller live. */
  private _wfLinkCap = 0;
  get wfLinkCap(): number { return this._wfLinkCap; }
  set wfLinkCap(fps: number) { this._wfLinkCap = fps > 0 ? fps : 0; this.link?.setUserCap(this._wfLinkCap); }
  /** The server's own top rate as the link controller knows it (0 = no controller yet) — the waterfall-speed buttons'
   *  live numbers are worked out from it (wfSpeedCap.speedNumbers). */
  get wfNativeFps(): number { return this.link?.nativeFps ?? 0; }
  private lastFrameAt    = 0;
  private lastReconnectAt = 0;
  private pingSentAt     = 0;
  private rttAvg         = 0;       // EMA of ping RTT
  private rttJit         = 0;       // median of |rtt − rttAvg| over rttHist
  private rttHist: number[] = [];   // the last 8 ping RTTs
  private lastLink: -1 | 0 | 1 | 2 | 3 = -1;

  /** Score the link like a phone signal indicator. Stalls are judged against
   *  the MEDIAN gap, so legit rate changes (idle divisor) don't read as loss. */
  /** ★★★ 12-17 FRAME GATING (native-everything): frames reach JS only when it has work with them (spec_socket.h setGate);
   *  applied to every socket this client opens. The link's frame bookkeeping (gap history, last arrival, frames on this
   *  socket) is then read from native, where every frame still arrives. Off = every frame through JS, as before. */
  private frameGate = false;
  private nativeLinkMed = NaN;
  private nativeLinkStalls = 0;
  setFrameGate(on: boolean) {
    this.frameGate = on;
    gateDiag({ uber: true, setFrameGate: on, wsAtSet: this.spectrumWs ? (typeof (this.spectrumWs as unknown as { setGate?: unknown }).setGate === 'function' ? 'native' : 'plain') : 'none' });
    (this.spectrumWs as unknown as { setGate?: (g: boolean) => void } | null)?.setGate?.(on);
  }
  private _gatedWs(): { linkStats(): NativeLinkStats | undefined; clearGaps(): void } | null {
    const w = this.spectrumWs as unknown as { isGated?: boolean; linkStats?: () => NativeLinkStats | undefined; clearGaps?: () => void } | null;
    return w?.isGated && w.linkStats && w.clearGaps ? (w as { linkStats(): NativeLinkStats | undefined; clearGaps(): void }) : null;
  }
  /** Gated: take the frame bookkeeping _emitSpectrum would have kept, from native. */
  private _syncNativeLink(): boolean {
    const gw = this._gatedWs();
    const st = gw?.linkStats();
    if (!st) { this.nativeLinkMed = NaN; return false; }
    if (st.frames > 0 && this.framesThisSocket === 0) { this.deadReopens = 0; this._setReconnecting(false); }
    if (st.frames > this.framesThisSocket) this.framesThisSocket = st.frames;
    if (st.lastAt > this.lastFrameAt) this.lastFrameAt = st.lastAt;
    this.nativeLinkMed = st.n >= 5 ? st.med : 120;
    this.nativeLinkStalls = st.stalls;
    return true;
  }
  private _clearGaps() {
    this.gapHist.length = 0;
    this._gatedWs()?.clearGaps();
  }

  private _evalLink() {
    let q: 0 | 1 | 2 | 3;
    if (!this.spectrumWs || this.spectrumWs.readyState !== WebSocket.OPEN) {
      q = 0;
    } else {
      const now = Date.now();
      const h = this.gapHist;
      let med = 120;
      let stalls = 0;
      if (this._syncNativeLink()) { med = this.nativeLinkMed; stalls = this.nativeLinkStalls; }   // ★ 12-17 gated
      else {
        if (h.length >= 5) {
          const s = [...h].sort((a, b) => a - b);
          med = s[s.length >> 1];
        }
        for (let i = 0; i < h.length; i++) if (h[i] > med * 2.5 + 50) stalls++;
      }
      const starving = this.lastFrameAt > 0 &&
        now - this.lastFrameAt > Math.max(2000, med * 4);
      /* ★★★ THE ROUND TRIP DEMOTES ONLY WHERE A PERSON WOULD NOTICE. `rttJit > 80` and
       *  `rttAvg > 400` sat two bars on a link with nothing whatever wrong with it: ordinary Wi-Fi
       *  jitters by more than 80 ms all day (power save, beacons, a busy AP), and this meter was
       *  yellow "a lot" on Stuart's own server while "everything is lightning fast response and
       *  stable" (2026-09-24). A meter that cries wolf on a perfect link teaches people to ignore
       *  it, which costs exactly the times it is right.
       *  ★★ AND IT MUST STILL CATCH A REALLY BAD ONE. The figures below are where a listener feels
       *     it: better than half a second before a control responds is fine, 2.5 s is not, and the
       *     browser's meter now uses the same two numbers so the two clients cannot disagree about
       *     one link. (Kiko's server was spiking to 4.5 s — that has to read red, and did not.)
       *  ★ The FRAME path is still the primary judge: stalls and starvation are what a listener
       *    actually sees, and they are unchanged. */
      if (now - this.lastReconnectAt < 8000 || stalls >= 3 || starving || this.rttAvg > 2500) {
        q = 1;
      } else if (stalls >= 1 || this.rttAvg > 600) {
        q = 2;
      } else {
        q = 3;
      }
    }
    /* ★★★ HOLD A LEVEL BEFORE SHOWING IT — the score above has no hysteresis, and a meter with none
     *  HUNTS. One late frame makes `stalls` 1, which is 3 bars down to 2 instantly; the sample then sits
     *  in a 40-deep history for about eight seconds at the five frames a second a busy Pi 2 sends, so the
     *  next late frame arrives while the last is still counted. Stuart, watching two apps do it at once:
     *  "both connection meters going 123 321 123 321 … its constantly hunting."
     *  ★★ What is wrong is the DISPLAY, not the score: the link really is varying, and the bars are meant
     *     to answer "is this connection healthy", which is a question about the last few seconds, not the
     *     last frame. So a new level has to survive three evaluations (~3 s) before it is published.
     *  ★ EXCEPT ZERO. A closed socket is not a fluctuation and must show immediately — a meter that
     *    politely waits three seconds to admit the connection has gone is the one lie it must never tell. */
    if (q === 0 || q === this.lastLink) {
      this.linkPending = q;
      this.linkPendingN = 0;
    } else if (q === this.linkPending) {
      this.linkPendingN++;
    } else {
      this.linkPending = q;
      this.linkPendingN = 1;
    }
    const settled = q === 0 || this.lastLink === -1 || this.linkPendingN >= 3;
    if (q !== this.lastLink && settled) {
      this.lastLink = q;
      this.linkPendingN = 0;
      this.callbacks.onLink?.(q);
    }
  }
  private linkPending: 0 | 1 | 2 | 3 = 3;
  private linkPendingN = 0;

  // ── Starvation watchdog + recovery ──────────────────────────────────────
  // See the constants block for why this exists and why detection is pong-first.
  //
  // It runs in EVERY app state, not just background. The brief that specified it
  // assumed foreground self-heals via SDRScreen's AppState handler — but that
  // handler only fires on a lock/unlock TRANSITION, which is a different thing
  // from "the app is awake". A foregrounded phone whose cellular flow is silently
  // rebound has exactly the same dead socket and no transition coming. Guarding
  // on pausedByApp alone is strictly safer, and the 15s rate limit means it
  // cannot collide with resumeSpectrum()'s own force-reopen.

  private watchdogTimer: ReturnType<typeof setInterval> | null = null;
  private wsOpenedAt        = 0;
  private framesThisSocket  = 0;
  private lastForceReopenAt = 0;
  private deadReopens       = 0;   // reopens that produced no frames
  private reconnecting      = false;

  /** Frame-staleness limit, derived from the divisor WE commanded rather than
   *  from observed gaps. Shared channels also apply a hardcoded ÷3 server-side,
   *  so allow for it. Base cadence is ~20fps (50ms). */
  private _staleLimitMs(): number {
    const expectedGap = 50 * this.rateDivisor * 3;
    return Math.max(STALE_MIN_MS, expectedGap * 8);
  }

  private _armWatchdog() {
    this._stopWatchdog();
    this.watchdogTimer = setInterval(() => this._watchdogTick(), WATCHDOG_TICK_MS);
  }

  private _stopWatchdog() {
    if (this.watchdogTimer) { clearInterval(this.watchdogTimer); this.watchdogTimer = null; }
  }

  private _watchdogTick() {
    if (this.destroyed || this.pausedByApp) return;
    const ws = this.spectrumWs;
    // Not OPEN = onclose already owns the recovery. Don't double-drive it.
    if (!ws || ws.readyState !== WebSocket.OPEN) return;
    this._syncNativeLink();   // ★ 12-17 gated: frames on this socket / last arrival come from native

    const now = Date.now();

    // 1. PONG TIMEOUT — the link stopped answering. Rate-agnostic, so it is the
    //    one detector a deliberately-slowed feed cannot fool.
    if (this.pingSentAt > 0 && now - this.pingSentAt > PONG_TIMEOUT_MS) {
      this.forceResubscribe('pong-timeout');
      return;
    }

    // 2. NO FIRST FRAME — the socket opened into a session that isn't there.
    if (this.framesThisSocket === 0 && this.wsOpenedAt > 0 &&
        now - this.wsOpenedAt > NO_FIRST_FRAME_MS) {
      this.forceResubscribe('no-first-frame');
      return;
    }

    // 3. FRAME STALENESS — backstop for a server that pongs but stops sending.
    if (this.framesThisSocket > 0 && this.lastFrameAt > 0 &&
        now - this.lastFrameAt > this._staleLimitMs()) {
      this.forceResubscribe('frames-stale');
      return;
    }
  }

  private _setReconnecting(busy: boolean) {
    if (busy === this.reconnecting) return;
    this.reconnecting = busy;
    this.callbacks.onReconnecting?.(busy);
  }

  /** Force a fresh spectrum socket. Public because the watch escalates into it
   *  (its own row-staleness knowledge is otherwise merely displayed) and the
   *  native network-path monitor fires it on a WiFi↔cellular hop.
   *
   *  Rate-limited: a flapping path must not churn server sessions. */
  forceResubscribe(reason: string) {
    if (this.destroyed || this.pausedByApp) return;
    const now = Date.now();
    if (now - this.lastForceReopenAt < FORCE_REOPEN_MS) {
      this.dbg(`force-resubscribe (${reason}) SUPPRESSED — ${Math.round((FORCE_REOPEN_MS - (now - this.lastForceReopenAt)) / 1000)}s left in window`);
      return;
    }
    this.lastForceReopenAt = now;
    this.dbg(`force-resubscribe (${reason})`);
    this._setReconnecting(true);
    this._stopWatchdog();
    // A socket we are replacing that never delivered a single frame is evidence
    // the SESSION is gone, not just the flow — and no number of reopens can fix
    // that, because only connect() re-registers. Counted HERE rather than at
    // detection: detection ticks every 2s and can fire repeatedly while a reopen
    // is rate-limited, which would have counted our own patience as failures.
    if (this.framesThisSocket === 0 && this.wsOpenedAt > 0) this.deadReopens++;
    // Same fresh-socket semantics as resumeSpectrum(): a half-open zombie never
    // fires onclose, so closing it is defensive, not a handshake.
    if (this.spectrumWs) {
      try { this.spectrumWs.close(); } catch { /* already dead */ }
      this.spectrumWs = null;
    }
    void this._reopenSequenced(reason);
  }

  /** The ordering connect() established, applied to every recovery path.
   *
   *  _scheduleReconnect used to reopen after a flat 3s with zero coordination.
   *  The native audio watchdog can take up to ~12s (8s staleness + 4s tick), so
   *  after an outage long enough for the server to reap the session, the spectrum
   *  would reopen FIRST against a session that no longer existed: the socket
   *  connects, receives nothing, and never retries. Audio confirms the session is
   *  alive; only then does the spectrum subscribe to it. */
  private async _reopenSequenced(reason: string) {
    // Escalation: the session itself is suspect. _openSpectrumWs never re-POSTs
    // /connection — only connect() does — so a reaped session can never be
    // re-registered by reopening alone, however many times we try.
    if (this.deadReopens >= REOPENS_BEFORE_RECHECK) {
      this.dbg(`${this.deadReopens} dead reopens — re-registering session`);
      try {
        await this._checkConnection();
        this.deadReopens = 0;
      } catch (e) {
        this.dbg('session re-register failed: ' + String(e));
      }
      if (this.destroyed || this.pausedByApp) { this._setReconnecting(false); return; }
    }

    await this._awaitAudioAlive();
    if (this.destroyed || this.pausedByApp) { this._setReconnecting(false); return; }

    this.dbg(`reopening spectrum (${reason})`);
    this._openSpectrumWs();
  }

  /** Resolve once native audio is confirmed carrying packets — or give up and let
   *  the caller open anyway (the session may be fine and only the spectrum dead).
   *
   *  Returns immediately on backends whose audio the native module does not own
   *  (OWRX/Kiwi push external PCM; a local/VibeServer shim runs its own socket),
   *  where there is no native liveness to wait for. */
  private async _awaitAudioAlive(): Promise<void> {
    const mod = VibePowerModule as unknown as {
      audioStaleness?: () => Promise<number>;
      revive?: () => void;
    } | null;
    if (typeof mod?.audioStaleness !== 'function') {
      await this._delay(AUDIO_SETTLE_MS);
      return;
    }

    const deadline = Date.now() + AUDIO_WAIT_MS;
    let revived = false;
    while (Date.now() < deadline) {
      let stale: number;
      try { stale = await mod.audioStaleness(); } catch { break; }
      // −1 = this backend's audio isn't the native engine's to vouch for.
      if (stale < 0) return;
      if (stale < 2) {
        this.dbg(`audio alive (${stale.toFixed(1)}s) — spectrum follows in ${AUDIO_SETTLE_MS}ms`);
        await this._delay(AUDIO_SETTLE_MS);
        return;
      }
      if (!revived) {
        revived = true;
        this.dbg(`audio stale (${stale.toFixed(1)}s) — reviving before spectrum`);
        mod.revive?.();
      }
      await this._delay(500);
    }
    this.dbg('audio never confirmed — opening spectrum anyway');
  }

  private _delay(ms: number): Promise<void> {
    return new Promise((r) => setTimeout(r, ms));
  }

  private _emitSpectrum(frequency: number, light = false) {
    // Frame inter-arrival tracking for link quality — on the native socket, by ARRIVAL time (see nativeFrameAt)
    const fNow = this.nativeFrameAt > 0 ? this.nativeFrameAt : Date.now();
    if (this.lastFrameAt > 0) {
      this.gapHist.push(fNow - this.lastFrameAt);
      if (this.gapHist.length > 40) this.gapHist.shift();
    }
    this.lastFrameAt = fNow;
    // FRAMES are the proof of recovery, not a socket that merely opened — a
    // reopen into a reaped session opens perfectly happily and delivers nothing.
    if (this.framesThisSocket === 0) this.deadReopens = 0;
    this.framesThisSocket++;
    this._setReconnecting(false);
    const s = this.status;
    s.centerHz = frequency;
    s.bwHz     = s.binBandwidth * s.binCount;

    // Unwrap FFT bin ordering from radiod (spectrum-display.js parity):
    // frames arrive as [positive freqs DC→+Nyquist, negative freqs −Nyquist→DC];
    // display needs [negative, positive]. Without this swap every signal is
    // drawn half the span away from its true frequency. this.bins stays in
    // WRAPPED order because delta-frame indices refer to wrapped positions.
    const n = this.bins.length;
    let out = EMPTY_BINS;
    if (!light) {
      const half = n >> 1;
      if (this.unwrapped.length !== n) this.unwrapped = new Float32Array(n);
      out = this.unwrapped;
      out.set(this.bins.subarray(half, half * 2), 0);
      out.set(this.bins.subarray(0, half), half);
    }

    // While zoom/pan is in flight, render frames under the PREDICTED geometry:
    // the view goes where the finger says instantly and stays put; data from
    // intermediate states is at most one RTT misplaced. Emitting each frame's
    // own (intermediate) geometry replays the whole transition as the echoes
    // arrive — that was the band-plan flash / view-reset glitch.
    const emit = { ...s };
    // The REAL centre of these bins — never overridden below. The watch crop indexes bins by
    // this; using the predicted emit.centerHz draws the signal offset from the VFO.
    emit.trueCenterHz = frequency;
    // ★★ …and their REAL span: the bins are at the server's rung (s.binBandwidth, from its config) even while bwHz below
    //   is the predicted view's. The waterfall places rows by this pair (SDRStatus.trueBwHz — the zoom-out smears).
    emit.trueBwHz = s.binBandwidth > 0 ? s.binBandwidth * n : undefined;
    const v = this.view;
    if (this._inFlight() && v.binBandwidth > 0) {
      emit.centerHz     = v.centerHz;
      emit.binBandwidth = v.binBandwidth;
      emit.bwHz         = v.binBandwidth * s.binCount;
    } else if (v.binBandwidth > 0 &&
               (Math.abs(frequency - v.centerHz) > 1 ||
                Math.abs(s.binBandwidth - v.binBandwidth) > v.binBandwidth * 1e-6)) {
      // Deviant frame with no request in flight — same unsolicited-change
      // treatment as configs: keep showing the stable view, let the settle
      // timer adopt whatever geometry survives the confirm window.
      emit.centerHz     = v.centerHz;
      emit.binBandwidth = v.binBandwidth;
      emit.bwHz         = v.binBandwidth * s.binCount;
      this._armSettle();
    }
    this.specFrames++;            // per-second count for the adaptive controller
    this.callbacks.onSpectrum(out, emit);
  }

  private _handleSpectrumMessage(msg: Record<string, unknown>) {
    /* ★★★ THE SERVER TELLS US WHEN IT REFUSES A REQUEST, AND WE DROPPED IT (2026-09-22 audit).
     *  UberSDR sends {type:"error", error, status} for a rate-limited command (429) and for a
     *  centre frequency outside the receiver's range (user_spectrum_websocket.go:414, 466-481).
     *  With no handler these reached only the "unhandled message" log, so a rejected pan left the
     *  waterfall drawn at a centre the server never took, with nothing on screen to say why.
     *  ★ The view is re-synced from the last config we DID get, so the picture matches the radio
     *    again; the listener is told in the server's own words. */
    if (msg.type === 'error') {
      const why = typeof msg.error === 'string' ? msg.error : 'the receiver refused that';
      const status = Number(msg.status) || 0;
      this.dbg(`server error${status ? ' ' + status : ''}: ${why}`);
      noteDecision('ubersdr', `server error ${status || '-'}: ${why}`);
      this.view.centerHz     = this.status.centerHz;
      this.view.binBandwidth = this.status.binBandwidth;
      this.callbacks.onRefused?.(why);
      return;
    }
    if (msg.type === 'pong') {
      if (this.pingSentAt > 0) {
        const rtt = Date.now() - this.pingSentAt;
        this.pingSentAt = 0;
        /* ★★★ MEDIANS, NOT EMAs (2026-09-22). One ping every 5 s, and on Wi-Fi a single one can
         *  come back 200-300 ms late (the radio dozing between pings) while the STREAM is clean —
         *  measured off the Pi 2: 234 frames, zero stalls, yet the meter sat yellow on Stuart's
         *  Wi-Fi devices. An EMA at 0.3 turned that one late ping into `rttJit > 80` for the next
         *  half-minute. The median of the last eight ignores an isolated spike and still sees a
         *  link that is genuinely jittery, because then MOST of the samples are. */
        this.rttHist.push(rtt);
        if (this.rttHist.length > 8) this.rttHist.shift();
        const med = (a: number[]) => { const s = [...a].sort((x, y) => x - y); return s[s.length >> 1]; };
        this.rttAvg = med(this.rttHist);
        this.rttJit = this.rttHist.length >= 3
          ? med(this.rttHist.map(r => Math.abs(r - this.rttAvg))) : 0;
      }
      return;
    }
    if (msg.type === 'config') {
      this._restoreViewOnConfig(msg);
      // Local hardware advertises its full span here → cap zoom-out to it.
      /* ★ UberSDR states its full-span view as defaultBinCount x defaultBinBandwidth
       *  (user_spectrum_websocket.go:1068-1069); `maxBandwidth` is a VibeServer field it never
       *  sends, so the zoom-out cap fell back to a guess (2026-09-22 audit). */
      if (typeof msg.maxBandwidth === 'number') this.maxSpanHz = msg.maxBandwidth;
      else if (typeof msg.defaultBinBandwidth === 'number' && typeof msg.defaultBinCount === 'number'
               && msg.defaultBinBandwidth > 0 && msg.defaultBinCount > 0)
        this.maxSpanHz = msg.defaultBinBandwidth * msg.defaultBinCount;
      if (typeof msg.centerFreq   === 'number') this.status.centerHz     = msg.centerFreq;
      if (typeof msg.binBandwidth === 'number') this.status.binBandwidth = msg.binBandwidth;
      if (typeof msg.binCount     === 'number') {
        this.status.binCount = msg.binCount;
        if (this.bins.length !== msg.binCount) this.bins = new Float32Array(msg.binCount);
      }
      this.status.bwHz = typeof msg.totalBandwidth === 'number'
        ? msg.totalBandwidth
        : this.status.binBandwidth * this.status.binCount;
      this.dbg(`config: ${this.status.binCount} bins @ ${this.status.binBandwidth} Hz ` +
               `centre ${this.status.centerHz} bw ${this.status.bwHz}`);
      /* ★★★ UberSDR HAS NO SHARED DIAL AND ITS config CARRIES NO vfo (2026-09-22). Every listener
       *  has their own VFO, tuned by the audio socket URL and our own tune messages — so there is no
       *  server dial to adopt. The shared-dial adopt/decline logic, noteServerFreq and the
       *  remembered-tune reconciliation live in VibeServerWsClient only. On UberSDR they never ran
       *  (no vfo, no shared): this is what they reduced to. */
      this.wantTune = null;
      // binBandwidth change ⇒ the session may have migrated shared↔private,
      // which resets the server-side poll divisor — re-assert ours.
      if (this.status.binBandwidth !== this.lastRateBinBw) {
        this.lastRateBinBw = this.status.binBandwidth;
        if (this.rateDivisor > 1 && this.spectrumWs?.readyState === WebSocket.OPEN) {
          this.spectrumWs.send(JSON.stringify({ type: 'set_rate', divisor: this.rateDivisor }));
        }
      }
      // In flight: echoes of intermediate requests. Internal state above must
      // track them (frames are ordered after their config on the same TCP
      // stream, so decode geometry stays consistent), but they must NOT drive
      // the UI — the settle timer adopts the final state once sends go quiet.
      if (this._inFlight()) return;
      // UNSOLICITED geometry change (no request of ours in flight): a session
      // resurrection/reconnect can briefly put the server back at full-span
      // defaults — emitting that directly flashes the band plan/ticks to
      // 0–30MHz for a frame (the idle flicker bug). This phone is the only
      // client of its session, so the server losing our geometry is always a
      // reset, never another user's tune: keep the UI pinned and RE-ASSERT our
      // view (idempotent if the server already has it). The settle timer then
      // adopts whatever the server finally acks.
      const v = this.view;
      // A remote local shim (VibeServer) recentres its capture when the VFO tunes
      // out of the captured band and pushes a fresh config — same span, new
      // centre. That is a LEGITIMATE follow, not a session reset, so adopt it
      // rather than re-asserting our stale centre (which would snap the waterfall
      // back). Distinguish it by binBandwidth being unchanged (a reset reverts to
      // full-span defaults, changing binBandwidth).
      const sameSpan = v.binBandwidth > 0 &&
        Math.abs(this.status.binBandwidth - v.binBandwidth) <= v.binBandwidth * 1e-6;
      if (this.isLocal && sameSpan && Math.abs(this.status.centerHz - v.centerHz) > 1) {
        this.view.centerHz     = this.status.centerHz;
        this.view.binBandwidth = this.status.binBandwidth;
        this.callbacks.onStatus({ ...this.status });
        return;
      }
      const unsolicitedChange = v.binBandwidth > 0 &&
        (Math.abs(this.status.centerHz - v.centerHz) > 1 ||
         Math.abs(this.status.binBandwidth - v.binBandwidth) > v.binBandwidth * 1e-6);
      /* ★★★ ON A SHARED DIAL, "UNSOLICITED" IS JUST SOMEBODY ELSE (Stuart, 2026-09-20). Re-asserting our own
       *  window is right on a PRIVATE receiver, where a centre we did not ask for means something went wrong.
       *  On a shared one it is exactly backwards: another listener tuned, and this drags the radio back to
       *  where WE were. Two app clients then fight over the capture — he tuned the iPhone to 99.7 MHz, the Mac
       *  hauled it back to 96.1, and both waterfalls emptied while the RDS followed the station nobody could
       *  see. The server says as much in its own config: "a joiner must adopt it rather than impose one".
       *  ★★ So here we adopt: fall through to the lines below, which take the server's centre as ours. */
      /* ★★★ UberSDR NEVER SENDS A CONFIG NOBODY ASKED FOR (2026-09-22 audit). sendStatus runs only
       *  in reply to reset / zoom / pan / set_rate / get_status, or once on connect
       *  (user_spectrum_websocket.go:414-648). So a config that differs from our view is not the
       *  server changing anything — it is OUR OWN ECHO arriving after the settle window closed,
       *  which on a slow link is routine: _armSettle adopts the old status at 300 ms, then the
       *  echo lands, differs, and this re-asserted the OLD view — undoing the user's zoom.
       *  ★★ The server also rounds binBandwidth to its own ladder (:524-562), so an echo is very
       *     often "different" by construction; matching on that was never sound here.
       *  ★ The re-assert exists for a shared dial, which UberSDR does not have. Adopt instead. */
      if (unsolicitedChange) {
        this.dbg(`config differs from our view (centre ${this.status.centerHz} bb `
               + `${this.status.binBandwidth}) — adopting it; on UberSDR it is our own echo`);
      }
      this.view.centerHz     = this.status.centerHz;
      this.view.binBandwidth = this.status.binBandwidth;
      this.callbacks.onStatus({ ...this.status });
      return;
    }
    // ★★★ EVERYTHING ELSE FALLS THROUGH TO HERE — AND USED TO DO SO IN SILENCE.
    //
    // A server adds a message, we ignore it, and the symptom surfaces somewhere unrelated with no
    // evidence attached. That has now cost us THREE separate investigations:
    //   • UberSDR's "are you still there?" LIVENESS PROBE — never handled, so the server gave up
    //     and the drop surfaced as a bare "disconnected". A failure message for a question.
    //   • KiwiSDR booting some clients after ~30 s — still unexplained, and the only remaining
    //     route to it is seeing what the server actually said.
    //   • Kiwi's rn/rt countdown, which we only found by reading their JavaScript.
    // Each was inferred over hours; ONE LOG LINE would have named them in minutes.
    //
    // ★ Cheap on purpose: __DEV__-gated console, but ALWAYS through onDbg, so it reaches the
    // in-app debug surface on a release build where the real reports come from. Truncated because
    // an unknown message may be large, and the TYPE is the part that matters.
    // ★ Server-specific messages (DAB on a VibeServer, and whatever ADS-B/AIS/ACARS/DRM bring)
    //   get their chance BEFORE the unhandled log, or every one of them reports itself as a
    //   protocol fault on the server that does speak them.
    if (this.handleServerMessage(msg)) return;

    if (typeof msg.type === 'string') {
      /* ★★★ BUILD THE LINE ONCE PER TYPE. `sig` and `adc` arrive twenty times a second EACH, and
       *     this ran JSON.stringify on every one of them — on the JS thread, for ever, to produce
       *     a line identical to the last forty thousand. The buffer already tallies repeats (see
       *     noteUnhandled), so the only thing left to save is the stringify itself, and it is the
       *     expensive half.
       *  ★★ THE COUNT STILL RISES, so "this arrives constantly" is still visible — that fact is
       *     diagnostic and the old design destroyed it by drowning in it.
       *  ★ Per socket generation: cleared on reconnect, so a type that appears only after a
       *    reconnect is still caught the first time it does. */
      if (this._loggedUnhandled.has(msg.type)) { noteUnhandled('ubersdr', `unhandled "${msg.type}"`); return; }
      this._loggedUnhandled.add(msg.type);
      const line = `unhandled "${msg.type}": ${JSON.stringify(msg).slice(0, 140)}`;
      this.dbg(line);
      // ★ ALSO into the ring buffer — dbg() reaches nothing on a release build, and release builds
      // are where the reports come from. See services/protocolLog.ts.
      noteUnhandled('ubersdr', line);
    }
  }

  /** onclose fired — the honest case, where the socket told us it died.
   *
   *  Still goes through _reopenSequenced: the close may have been an outage long
   *  enough for the server to reap the session, and reopening into a reaped
   *  session is Hole 2. No rate limit here (a close is self-limiting), but the
   *  reconnecting flag is raised so the watch shows a recovery rather than a
   *  black screen. */
  /** ★ Types already written to the protocol log — see the note where it is used. */
  private _loggedUnhandled = new Set<string>();

  private _scheduleReconnect() {
    if (this.destroyed || this.pausedByApp) return;
    if (this.refused) return;        // a refusal is final until the user acts
    this._setReconnecting(true);
    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = null;
      if (this.destroyed || this.pausedByApp) return;
      void this._reopenSequenced('onclose');
    }, 3000);
  }
}
