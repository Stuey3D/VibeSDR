// KiwiAdapter — native KiwiSDR backend (v3b3). Two WebSockets to
// ws(s)://host:port/<prefix>/<ts>/{SND,W/F}, where <prefix> is `ws/kiwi` on a real KiwiSDR and
// `kiwi` on a Web-888 / RaspSDR — see KIWI_WS_PREFIX and isKiwiProtocol() in sdrTypes for why
// the same protocol lives at two URLs. Mirrors the shipped OWRX approach:
// everything (control, waterfall, audio decode) lives in TS, and decoded PCM is
// pushed to the native player via pushExternalPcm so background audio works the
// same as OWRX. No native Kiwi engine, no Kiwi server-side extensions (deferred —
// VibeSDR has its own decoders).
//
// Protocol distilled from the reference KiwiSDR web client (openwebrx.js /
// audio.js / kiwi_util.js) + v3 brief §4–5:
//  - Control plane: space-separated `SET key=val …` text commands.
//  - SND frame:  [0..2]="SND" [3]=flags [4..7]=seq LE [8..9]=smeter u16 BE
//                payload @10 (mono): IMA-ADPCM (kiwi) if COMPRESSED else s16 BE.
//                dBm = smeter/10 − 127.
//  - W/F frame:  4-byte tag, u32[1]=x_bin, u32[2]=(zoom&0xffff)|(flags<<16),
//                u32[3]=seq, bins (u8) @16; ADPCM (kiwi) if COMPRESSED then drop
//                first 10. Relative level → frameSink auto-ranges.
//  - Server-side zoom 0..14: span = 30 MHz / 2^z, centred on cf (kHz).
//  - Keepalive: `SET keepalive` ~1 Hz on BOTH sockets or the server kicks us.

import type { SDRMode, SDRStatus } from './UberSDRClient';
import { noteUnhandled } from './protocolLog';
import { guard } from './faultLog';
import type {
  SDRBackend, BackendCallbacks, BackendCapabilities, BackendKind,
} from './SDRBackend';
import { NativeModules } from 'react-native';
import { ImaAdpcmDecoder, decodeKiwiWaterfallFrame } from './imaAdpcm';
import { getKiwiIdent, sanitizeIdent } from './kiwiIdent';
import { withKiwiProxyPort } from '../utils/kiwiProxy';

const Vibe = NativeModules.VibePowerModule as {
  startExternalAudio?: (rate: number, pauseMode?: string) => void;
  pushExternalPcm?: (b64: string, rate: number, channels: number) => void;
  stopExternalAudio?: () => void;
} | undefined;

// Native decoder sidecar (decodes the backend audio for the client decoders).
const VibeLocal = NativeModules.VibeLocalSDR as {
  feedDecoderPcm?: (b64: string, rate: number) => void;
  setDecoderFreq?: (hz: number) => void;
} | undefined;

/* ★★★ WE SAY WHO WE ARE — ON A KIWI TOO. Until 2026-09-17 this adapter presented a copied
 *  Safari User-Agent, because a KiwiSDR classifies a non-browser connection as an "ext_api"
 *  client and an owner may time-limit or refuse those. That was the one place the app hid
 *  itself, and it was deceptive. Stuart, 2026-09-17: "It is deceptive and wrong … I want to
 *  show we are a good app and respect server owners wishes and not hide who we are. If more
 *  servers block us then so be it." So the Kiwi sockets carry the same VibeSDR/<version>
 *  User-Agent as every other receiver we visit, an owner can allow or refuse us by name, and
 *  whatever an owner decides about API clients applies to us as it would to any other. The
 *  ident (`SET ident_user=`) still carries the user's own name or callsign. */
import { USER_AGENT } from '../constants/version';
const KIWI_UA = USER_AGENT;

const KIWI_FULL_BW = 30_000_000;   // zoom 0 span (Hz) — Kiwi's nominal 0–30 MHz
// 12, not the server's 14. 30 MHz / 2^12 = 7.3 kHz min span; 2^14 = 1.8 kHz is NARROWER
// than an SSB channel, so one contact overran the screen and auto-contrast flooded it with
// white. Matches UberSDRClient's device-confirmed 6 kHz max-zoom floor. Drives Buddy too.
const KIWI_MAX_ZOOM = 12;
const WF_BINS = 1024;              // Kiwi waterfall is a fixed 1024-bin row

import { receiverPlaceLine } from './grid';
import { bytesToBase64 } from './base64';   // ★ the shared pair-table encoder
import { ExtAudioOut } from './extAudioOut';   // ★ V12 two servers: main player or second voice
import { toWsUrl } from '../utils/serverUrl';

// SND flags (audio.js)
const SND_COMPRESSED    = 0x0010;
const SND_LITTLE_ENDIAN = 0x0080;
const SND_STEREO        = 0x0008;
// W/F flags (openwebrx.js `wf`)
const WF_COMPRESSED = 1;

/** Internal SDRMode → Kiwi wire mode + default passband (Hz). cwu/cwl ride cw. */
const KIWI_MODE: Record<SDRMode, { mod: string; lo: number; hi: number }> = {
  usb: { mod: 'usb',  lo:   300, hi:  2700 },
  lsb: { mod: 'lsb',  lo: -2700, hi:  -300 },
  am:  { mod: 'am',   lo: -4900, hi:  4900 },
  sam: { mod: 'sam',  lo: -4900, hi:  4900 },
  fm:  { mod: 'nbfm', lo: -6000, hi:  6000 },
  nfm: { mod: 'nbfm', lo: -6000, hi:  6000 },
  cwu: { mod: 'cw',   lo:   300, hi:   700 },
  cwl: { mod: 'cw',   lo:  -700, hi:  -300 },
  wfm: { mod: 'nbfm', lo: -6000, hi:  6000 }, // unused (Kiwi has no WFM) — local-only mode
  drm: { mod: 'am',   lo: -5000, hi:  5000 }, // unused — V12 DRM is offered only on a VibeServer that lists it
  // ★ unused — the V12 synchronous AM family and FreeDV are offered only on a VibeServer that lists them
  sau:   { mod: 'am',  lo: -4900, hi:  4900 },
  sal:   { mod: 'am',  lo: -4900, hi:  4900 },
  ecssu: { mod: 'usb', lo:   300, hi:  2700 },
  ecssl: { mod: 'lsb', lo: -2700, hi:  -300 },
  amst:  { mod: 'am',  lo: -4900, hi:  4900 },
  dsb:   { mod: 'am',  lo: -4900, hi:  4900 },   // ★ VibeServer only (never offered on a Kiwi)
  freedv: { mod: 'usb', lo:  300, hi:  2700 },
  m17:    { mod: 'nbfm', lo: -4500, hi: 4500 },   // ★ unused — V12 M17 is offered only on a VibeServer that lists it
  dvsig:  { mod: 'nbfm', lo: -6000, hi: 6000 },   // ★ unused — V12 DV ID likewise
};

/** Which dialect of the Kiwi URL a receiver wants. Same wire protocol either way — the ONLY
 *  difference is this string, and getting it wrong means the server closes the socket without
 *  sending a byte. `no_wf` (waterfall-less) exists on both and is deliberately not offered:
 *  the app always wants a waterfall. */
export type KiwiVariant = 'kiwi' | 'web888';
export const KIWI_WS_PREFIX: Record<KiwiVariant, string> = {
  kiwi:   'ws/kiwi',   // upstream KiwiSDR (jks-prv), mongoose-7 API — needs the `ws/` marker
  web888: 'kiwi',      // Web-888 / RaspSDR fork — predates it, rejects `ws/` outright
};

const KIWI_CAPS: Omit<BackendCapabilities, 'freqRange'> = {
  profiles: false,
  serverSideZoom: true,
  smeter: 'header',
  zoomSteps: KIWI_MAX_ZOOM + 1,   // 0..14 → 15 discrete levels
  chat: false,
  serverNR: false,
  maxBandwidth: { default: 6000, am: 9800, sam: 9800, fm: 12000, nfm: 12000 },
};

export class KiwiAdapter implements SDRBackend {
  /** A getter, not a field: the variant can flip mid-handshake (tryOtherWsPrefix), and after it
   *  does, `kind` must report what we are actually talking to — but only once a receiver has
   *  CONFIRMED it by answering. An unconfirmed swap is a guess; see label(). */
  get kind(): BackendKind { return this.variantConfirmed ? this.variant : this.askedVariant; }
  readonly caps: BackendCapabilities = { ...KIWI_CAPS, freqRange: [0, KIWI_FULL_BW] };
  readonly uuid: string;

  private cb: BackendCallbacks;
  private wsBase: string;
  private password: string;
  private ts = Date.now();

  /** Kiwi dialect — from the caller's server type, then self-corrected once if we guessed wrong. */
  private variant: KiwiVariant;
  private get wsPrefix(): string { return KIWI_WS_PREFIX[this.variant]; }
  /** What the CALLER said this receiver is, never overwritten. The dialect probe is a guess until
   *  something answers, and an unanswered guess must not be reported to the user as fact — see
   *  label(). */
  private readonly askedVariant: KiwiVariant;
  /** The URL-dialect probe fires at most once per adapter. See tryOtherWsPrefix(). */
  private prefixSwapped = false;
  /** Has the server said ANYTHING on this attempt? The one signal that separates a wrong URL
   *  (closed with zero bytes) from a receiver that answered and then refused us. Reset per
   *  attempt, because it gates the swap — use variantConfirmed for anything durable. */
  private sawServerMsg = false;
  /** ★★★ HAS A RECEIVER ACTUALLY ANSWERED ON THE CURRENT PREFIX? Only that is evidence of which
   *  dialect it really speaks. Unlike sawServerMsg this is never reset: a reconnect does not
   *  un-learn what the receiver already told us. */
  private variantConfirmed = false;

  /** How to name this receiver to the user — "KiwiSDR" or "Web-888".
   *
   *  ★★★ A FAILED PROBE MUST NOT RENAME SOMEONE'S RADIO. This used to read `this.variant`, which
   *  the retry mutates. A receiver that refuses us with ZERO bytes is indistinguishable from a
   *  wrong URL, so the swap fires, the second attempt fails too, and every message then described
   *  a KiwiSDR — picked from the KiwiSDR directory — as "This Web-888…". Reported 2026-08-03
   *  against a Kiwi that blocks app clients (it fails on the shipped build too, so the refusal is
   *  real; only the NAME was ours).
   *
   *  ★ That is the same class of fault as the bug this whole change exists to fix: the app stating
   *    something false about the user's own hardware. It is worse than saying nothing, because it
   *    sends someone looking for a Web-888 problem they do not have.
   *
   *  ★★ So: report the confirmed dialect if a receiver has spoken to us, otherwise report what the
   *     caller asked for. Never the untested half of a swap. */
  private label(): string {
    const v = this.variantConfirmed ? this.variant : this.askedVariant;
    return v === 'web888' ? 'Web-888' : 'KiwiSDR';
  }

  private sndWs: WebSocket | null = null;
  private wfWs: WebSocket | null = null;
  private keepalive: ReturnType<typeof setInterval> | null = null;
  /** ★ When the server last said `too_busy`. See the too_busy case and _tooBusyClose(). */
  private tooBusyAt = 0;
  /** Did a close follow a too_busy closely enough to be that rejection taking effect? */
  private _tooBusyClose(): boolean { return this.tooBusyAt > 0 && Date.now() - this.tooBusyAt < 5000; }
  // ── Incoming-rate readout ───────────────────────────────────────────────────
  // ★ Kiwi reported neither KB/s nor fps — the readout was simply blank, exactly
  // as it was on OWRX. Counts BOTH sockets: Kiwi decodes its audio in JS (IMA
  // ADPCM on SND), so unlike the natively-decoded backends we can report the true
  // total the link is carrying, which is the number that decides whether a server
  // is viable over the phone relay.
  private rateTimer: ReturnType<typeof setInterval> | null = null;
  private wfFrames = 0;
  private rxBytes  = 0;

  // RX / tuning state
  private rxBw = KIWI_FULL_BW;           // MSG bandwidth (usually 30 MHz)
  private trueAudioRate = 12000;         // MSG sample_rate (fractional)
  private freq = 9_600_000;              // tuned Hz
  private mode: SDRMode = 'am';
  private bwLow = -4900;
  private bwHigh = 4900;

  // View (server-side zoom)
  private viewCenter = KIWI_FULL_BW / 2;
  private viewBw = KIWI_FULL_BW;
  private viewInit = false;
  /** Caller had no remembered tune, so the receiver's own `init.freq`/`init.mode` may be adopted. */
  private allowServerDefault = false;
  /** `cfg` can arrive more than once; the landing spot is a first-connect decision only. */
  private adoptedDefaults = false;
  private followVfo = true;               // VFO lock (true = view follows VFO)

  /** ★★ V12 two servers: where the decoded PCM goes — the main player (the old path, call for call) or the second voice
   *  (src/services/extAudioOut.ts). Set by dualServer, never by this adapter. */
  readonly audioOut = new ExtAudioOut();
  private lastDecoderFreq = -1;          // last dial Hz pushed to the FT8 sidecar
  private audioDec = new ImaAdpcmDecoder('kiwi', -32768, 32767);
  private started = false;
  private sndReady = false;
  private wfReady = false;

  // Connection meter (0–3 bars) from audio-frame inter-arrival — flaky links
  // stall/space the SND frames out, which is exactly the stutter the user hears.
  private gapHist: number[] = [];
  private lastFrameAt = 0;
  private connectedAt = 0;
  private lastLink = -1;

  /** Name/callsign sent as `SET ident_user=`. Loaded from the saved global identity; falls back
   *  to a non-blank default so we never connect anonymously (a common blacklist trigger). The
   *  load is local and fast, and the ident isn't sent until the SND socket's auth (a network
   *  round-trip later), so it's always ready in time. */
  private ident = 'VibeSDR';

  constructor(baseUrl: string, uuid: string, callbacks: BackendCallbacks, password?: string,
              variant: KiwiVariant = 'kiwi') {
    this.uuid = uuid;
    this.cb = callbacks;
    this.password = password ?? '';
    this.variant = variant;
    this.askedVariant = variant;
    this.wsBase = KiwiAdapter.toWsBase(baseUrl);
    getKiwiIdent().then((v) => { const s = sanitizeIdent(v); if (s) this.ident = s; }).catch(() => {});
  }

  /** http(s)/ws(s)://host:port[/…] → ws(s)://host:port (no trailing path). */
  static toWsBase(baseUrl: string): string {
    // ★★ proxy.kiwisdr.com listens on 8073 only — see utils/kiwiProxy.ts (47 % of public Kiwis).
    // ★ wss follows the scheme, never the port — utils/serverUrl.ts (GitHub #52).
    return toWsUrl(withKiwiProxyPort(baseUrl.trim())).replace(/\/ws(\/.*)?$/, '');
  }

  /** 1 Hz readout. Rung 1 / never settling: the adaptive ladder for Kiwi lives in
   *  Jr, not here — the phone runs Kiwi unthrottled — so it must not clamp the
   *  link bars, which take the WORST of gap quality and rung. */
  private startRateMeter(): void {
    if (this.rateTimer) return;
    this.rateTimer = setInterval(() => {
      const fps = this.wfFrames, kbps = this.rxBytes / 1024;
      this.wfFrames = 0; this.rxBytes = 0;
      this.cb.onLinkRate?.(1, false, fps, kbps);
    }, 1000);
  }
  private stopRateMeter(): void {
    if (this.rateTimer) { clearInterval(this.rateTimer); this.rateTimer = null; }
    this.wfFrames = 0; this.rxBytes = 0;
  }

  private url(stream: 'SND' | 'W/F'): string {
    return `${this.wsBase}/${this.wsPrefix}/${this.ts}/${stream}`;
  }

  /** Receiver location from the Kiwi /status text endpoint (`gps=(lat, lon)`)
   *  → ITU region, for custom Kiwi hosts not carrying a directory longitude. */
  private async fetchReceiverLon(): Promise<void> {
    try {
      const http = this.wsBase.replace(/^wss:\/\//, 'https://').replace(/^ws:\/\//, 'http://');
      const r = await fetch(http + '/status', { signal: AbortSignal.timeout(8000) });
      if (!r.ok) return;
      const text = await r.text();
      /* ★ THE SAME PAGE NAMES THE RECEIVER — read it here rather than asking the Kiwi twice (we are a
       *  guest on somebody else's receiver; see third_party_receiver_etiquette). Kiwi percent-encodes
       *  the admin's text on /status. */
      const field = (k: string) => {
        const v = new RegExp('^' + k + '=(.*)$', 'm').exec(text)?.[1] ?? '';
        try { return decodeURIComponent(v).trim(); } catch { return v.trim(); }
      };
      const kName = field('name'), kLoc = field('loc');
      const m = /gps=\(([-\d.]+),\s*([-\d.]+)\)/.exec(text);
      // ★ Place · coordinates · locator, as a VibeServer's badge reads (2026-10-05) — from the gps= on this same page.
      const kLine = receiverPlaceLine(kLoc, m ? Number(m[1]) : null, m ? Number(m[2]) : null);
      if (kName) this.cb.onReceiverIdent?.({ name: kName, location: kLine || undefined });
      if (m) {
        const lat = Number(m[1]); const lon = Number(m[2]);
        if (Number.isFinite(lon)) this.cb.onReceiverLon?.(lon);
        // Full receiver position → spot distances + FT8 map (on-device decoder).
        if (Number.isFinite(lat) && Number.isFinite(lon)) this.cb.onReceiverLoc?.(lat, lon);
      }
    } catch {}
  }

  // ── connect ────────────────────────────────────────────────────────────────
  connect(frequency?: number, mode?: SDRMode, opts?: { allowServerDefault?: boolean }): Promise<void> {
    this.fetchReceiverLon();
    // Only ever true on a first visit — a remembered tune wins, so the screen leaves it unset then.
    this.allowServerDefault = opts?.allowServerDefault === true;
    this.adoptedDefaults = false;
    if (frequency) this.freq = frequency;
    if (mode) { this.mode = mode; const p = KIWI_MODE[mode]; this.bwLow = p.lo; this.bwHigh = p.hi; }
    // ★★★ A reconnect that did not pass through disconnect() left the OLD 1 Hz
    // keepalive running, and the handle was then overwritten below — so it could
    // never be cleared, and it kept firing at the NEW sockets. Two reconnects and
    // the server sees 3 `SET keepalive` per second, for ever. Kiwi rate-limits its
    // control plane, which makes this a candidate for the drops we cannot explain:
    // admitted, streams for ~10 s, cut. ★ Testable prediction — if this is it, the
    // drops follow a RECONNECT and never a first connect.
    //
    // ★★★ 2026-07-31 — A STRONGER VERSION OF THE SAME HYPOTHESIS, and it survives the stacking fix
    // below. Even with NO stacking we were sending at 1 Hz, while Kiwi's OWN browser client sends
    // every 5 s (verified in kiwisdr.min.js — see the keepalive block). A rate limiter calibrated
    // to the reference client would see us at FIVE TIMES the expected rate: admitted, watched
    // briefly, cut. Stuart's read, 2026-07-31, and it fits the ~30-second boots better than
    // stacking does because it needs no reconnect.
    // ★★ The interval is now 5 s to match. **NEW TESTABLE PREDICTION: the boots stop entirely.**
    // If they persist at 5 s, rate limiting is exonerated and the answer is in the unhandled-MSG
    // log added the same day (see onMsg's default case).
    this.stopKeepalive();
    this.started = true;
    this.viewInit = false;
    this.wfOpened = false;
    this.connectedAt = Date.now();
    this.gapHist = []; this.lastFrameAt = 0; this.lastLink = -1;
    this.verMaj = null; this.verMin = null; this.serverInfoSent = false;
    this.everConnected = false; this.errorShown = false;
    this.prefixSwapped = false;

    return new Promise<void>((resolve, reject) => {
      let settled = false;
      this._done = () => { if (!settled) { settled = true; resolve(); } };
      this._fail = (e: any) => { if (!settled) { settled = true; reject(e); } };
      // Resolve once audio params are away (we're effectively connected); guard
      // with a timeout so a silent server still rejects. Re-armed if the URL-dialect
      // probe restarts the handshake, so the retry gets a full budget of its own.
      this.armHandshakeTimeout();
      this._onConnected = () => {
        if (this.handshakeTimer) { clearTimeout(this.handshakeTimer); this.handshakeTimer = null; }
        this.cb.onConnect(); this._done?.();
      };
      this.openSockets();
    });
  }

  private _done: (() => void) | null = null;
  private _fail: ((e: any) => void) | null = null;
  private handshakeTimer: ReturnType<typeof setTimeout> | null = null;
  private armHandshakeTimeout(): void {
    if (this.handshakeTimer) clearTimeout(this.handshakeTimer);
    this.handshakeTimer = setTimeout(() => {
      this.handshakeTimer = null;
      this._fail?.(new Error(`${this.label()} handshake timed out`));
    }, 12000);
  }

  /** Open (or re-open, after a dialect swap) both sockets and start the keepalive. */
  private openSockets(): void {
    const fail = (e: any) => this._fail?.(e);
    this.wfOpened = false;
    this.sawServerMsg = false;
    // Open the SND socket FIRST. The reference client only opens W/F *after*
    // the SND auth succeeds (kiwi.js: "repeat the auth for the second
    // websocket … we only get here if the first auth has worked"). Opening
    // both at once makes the Kiwi drop the SND connection after a few seconds.
    try {
      this.sndWs = new (WebSocket as any)(this.url('SND'), null, { headers: { 'User-Agent': KIWI_UA } }) as WebSocket;
    } catch (e) { fail(e); return; }
    this.sndWs.binaryType = 'arraybuffer';

    this.sndWs.onopen = () => {
      this.dbg('SND open');
      // ★★ '#' MEANS "NO PASSWORD", NOT AN EMPTY STRING. Kiwi's own client:
      //      pwd = (pwd != '') ? pwd : '#';
      //      ext_send('SET auth t=' + conn_type + ' p=' + pwd + ipl + reset_s, ws);
      // We sent `p=` with nothing after it. Verified 2026-07-31 that this alone does NOT fix the
      // receivers that refuse us after ~10 s — so it is not the cause of that — but behaving
      // identically to the reference client on someone else's hardware is the whole point of
      // memory/third_party_receiver_etiquette.md, and an empty field is the sort of thing a
      // stricter server is entitled to reject.
      this.sndSend(`SET auth t=kiwi p=${this.password || '#'}`);
      // Ident goes EARLY, right after auth — a "require name/callsign" server checks it at
      // connect time, so sending it late (buried in the RX params) means the refusal has
      // already happened. See kiwiIdent / IdentModal.
      this.sndSend(`SET ident_user=${this.ident}`);
      this.sndSend('SERVER DE CLIENT openwebrx.js SND');
      // RX params (which START the audio stream) — a short tick lets the
      // server process auth first; also re-asserted on the audio_rate MSG.
      setTimeout(() => { if (this.started) this.sendRxParams(); }, 150);
    };
    /* ★★★ GUARDED PER MESSAGE, AND openWf() IS NOT BEHIND IT. The old single try around both
     *  meant one MSG that threw also skipped openWf(), so a bad first message left the waterfall
     *  socket unopened — and the catch only reached dbg(), which goes nowhere in a release build.
     *  Now each frame (and each MSG key, see onText) is its own guarded unit (faultLog). */
    this.sndWs.onmessage = (e) => {
      if (typeof e.data === 'string') {
        const t = e.data;
        guard('kiwi-snd', 'text', () => this.onText(t, 'SND'));
      } else {
        const u8 = new Uint8Array(e.data as ArrayBuffer);
        this.rxBytes += u8.length;
        this.startRateMeter();
        guard('kiwi-snd', 'binary', () => this.onBinaryFrame(u8, 'SND'), `len=${u8.length}`);
      }
      guard('kiwi-snd', 'open-wf', () => this.openWf());
    };
    // ★ Both of these DEFER to the URL-dialect probe. A wrong prefix surfaces as an error
    // immediately followed by a close, and failing the promise from either one would reject the
    // connect before the retry ever ran. canSwapWsPrefix() only holds while the server has said
    // nothing at all, so a genuine refusal still reports on the first attempt.
    this.sndWs.onerror = () => {
      this.dbg('SND error');
      if (this.canSwapWsPrefix()) return;      // the close that follows drives the retry
      fail(new Error(`${this.label()} SND socket error`));
    };
    this.sndWs.onclose = (ev: any) => {
      this.dbg('SND close code=' + ev?.code + ' reason=' + ev?.reason);
      if (this.tryOtherWsPrefix()) return;
      this.onSocketDrop(ev?.reason ?? '');
      fail(new Error(`${this.label()} SND closed`));
    };

    // Open W/F right away too (both share this.ts). The first-SND-MSG gate
    // (openWf in onmessage) is kept as a no-op fallback via the wfOpened guard.
    this.openWf();

    // Keepalive on BOTH sockets — Kiwi kicks a client that stops sending it.
    //
    // ★★★ 5 SECONDS, MATCHING KIWI'S OWN CLIENT. We sent this at 1 Hz, five times more often
    // than the browser does for no benefit. Verified against the receiver's own
    // `kiwisdr.min.js` (2026-07-31):
    //     window.setInterval(send_keepalive, 5000);                       // main
    //     setInterval(function(){ ext_send("SET keepalive"); }, 5000);    // extensions
    //     setInterval(function(){ msg_send('SET keepalive'); … }, 2500);  // queue/monitor
    //
    // ★★★ AND IT CORRECTS memory/third_party_receiver_etiquette.md, which claimed our keepalive
    // "DEFEATS the server's own 'are you still there' kick". IT DOES NOT — the official client
    // sends it unconditionally on a timer as well, so this is transport liveness, not presence.
    // Kiwi's inactivity timeout is driven by something else (user commands, and the rn/rt
    // counter its client watches). That claim was the entire reason the app grew its own
    // 30-minute hand-back; the premise was false.
    // ★ Do NOT make this activity-driven. Stopping it gets us kicked, and it would make us
    // behave UNLIKE the reference client on somebody else's receiver — the opposite of the
    // etiquette we are trying to keep.
    this.stopKeepalive();          // a dialect retry must not stack a second one
    this.keepalive = setInterval(() => {
      this.sndSend('SET keepalive');
      this.wfSend('SET keepalive');
    }, 5000);
  }

  /** ★★★ NO DIRECTORY HAS A WEB-888 TYPE, so detecting the fork from its landing page fixes the
   *  ADD-SERVER path and nothing else. Checked 2026-08-03: Receiverbook's feed emits exactly
   *  three receiver types (`KiwiSDR`, `OpenWebRX`, `WebSDR`) and kiwisdr.com's list is Kiwis by
   *  definition — so a Web-888 listed anywhere is listed as a KiwiSDR, and rightly, because that
   *  is what it is compatible with. fetchKiwiList() now reads each row's `sw_version` and tags
   *  `Web888_*` correctly, but Receiverbook publishes no such field and older/renamed firmware
   *  will slip through. This probe is what catches the remainder.
   *
   *  A wrong prefix fails in ONE unmistakable way: the server closes having sent NOTHING. RaspSDR
   *  returns NULL from rx_server_websocket before a byte goes out (rx_server.cpp:280). Every real
   *  rejection — badp, too_busy, ip_limit, owner block — arrives AFTER a MSG or two, because the
   *  server has to admit us before it can refuse us. So `sawServerMsg` is the discriminator, and
   *  it is the reason this cannot swallow a genuine refusal.
   *
   *  ★★ THE ASYMMETRY IS REAL, AND IT IS NOT WHAT THE SOURCE SUGGESTS. Reading upstream, the
   *  non-`ws/` branch looks like a failure path — it sets `isWebSocket = false`. It is not:
   *  grep the file and that variable is only ever PRINTED, never branched on. Measured 2026-08-03
   *  against two v1.902 receivers (kiwisdr.areg.org.au, sdr.ironstonerange.com): both stream
   *  perfectly over the bare `kiwi/<ts>/…` path, so `kiwi/` is in fact the MORE compatible of the
   *  two and the web888→kiwi direction of this swap is close to dead code.
   *  ★ DO NOT therefore collapse the two and send `kiwi/` to everything. `ws/kiwi/` is what the
   *    reference client sends and what upstream documents, and looking exactly like the reference
   *    client on someone else's receiver is the standing rule in this file (see KIWI_UA, the `p=#`
   *    note, the 5 s keepalive). Two hosts out of 839 is not a mandate to diverge from it — and
   *    the retry below already costs a wrong guess only one socket.
   *
   *  ★ ONCE per connect, and only before the first MSG. Retrying a receiver in a loop is exactly
   *    what gets an address blacklisted — see memory/third_party_receiver_etiquette.md.
   *  ★ A FRESH `ts`. The tstamp keys the connection server-side; reusing the one the dying socket
   *    owns risks matching that half-closed conn instead of allocating a new channel.
   */
  private canSwapWsPrefix(): boolean {
    return this.started && !this.prefixSwapped && !this.sawServerMsg;
  }
  private tryOtherWsPrefix(): boolean {
    if (!this.canSwapWsPrefix()) return false;
    const was = this.wsPrefix;
    this.prefixSwapped = true;
    this.variant = this.variant === 'web888' ? 'kiwi' : 'web888';
    // ★ Name the PREFIX, not a product. label() deliberately refuses to report an unconfirmed
    //   swap, so calling it here printed "retrying as KiwiSDR (/kiwi/)" — the old name against the
    //   new path. The prefix is the only fact at this point.
    this.dbg(`closed with no reply on /${was}/ — retrying at /${this.wsPrefix}/`);
    this.stopKeepalive();
    this.closeSocket('sndWs');
    this.closeSocket('wfWs');
    this.ts = Date.now();
    this.armHandshakeTimeout();     // the retry gets a full handshake budget
    this.openSockets();
    return true;
  }

  /** When audio actually started flowing this session — for the short-session test in
   *  onSocketDrop (admitted, streamed, cut in seconds = a receiver limit, not a lost link). */
  private streamStartedAt = 0;
  private streamedFor(): number { return this.streamStartedAt ? Date.now() - this.streamStartedAt : 0; }

  private _onConnected: (() => void) | null = null;
  private wfOpened = false;

  /** Open the W/F socket AFTER the SND auth (first SND MSG ⇒ auth processed),
   *  matching the reference client's two-step handshake. */
  private openWf(): void {
    if (this.wfOpened || !this.started) return;
    this.wfOpened = true;
    try { this.wfWs = new (WebSocket as any)(this.url('W/F'), null, { headers: { 'User-Agent': KIWI_UA } }) as WebSocket; }
    catch (e) { this.dbg('WF open failed: ' + e); return; }
    this.wfWs.binaryType = 'arraybuffer';
    this.wfWs.onopen = () => {
      this.dbg('WF open');
      this.wfSend(`SET auth t=kiwi p=${this.password}`);
      this.wfSend('SERVER DE CLIENT openwebrx.js W/F');
      this.wfSend('SET send_dB=1');
      this.wfSend('SET wf_comp=1');
      this.wfSend(`SET wf_speed=${this.wfSpeedLever()}`);
      this.wfSend('SET maxdb=-10 mindb=-110');
      this.sendZoom();              // initial full-span view
    };
    this.wfWs.onmessage = (e) => {
      if (typeof e.data === 'string') {
        const t = e.data;
        guard('kiwi-wf', 'text', () => this.onText(t, 'W/F'));
      } else {
        const u8 = new Uint8Array(e.data as ArrayBuffer);
        this.rxBytes += u8.length; this.wfFrames++;   // fps = WATERFALL rows
        this.startRateMeter();
        guard('kiwi-wf', 'binary', () => this.onBinaryFrame(u8, 'W/F'), `len=${u8.length}`);
      }
    };
    this.wfWs.onerror = () => { this.dbg('WF error'); };
    this.wfWs.onclose = (ev: any) => {
      this.dbg('WF close code=' + ev?.code + ' reason=' + ev?.reason);
      // ★ Both sockets carry the same wrong prefix, so W/F is closed by the server too — and it
      // often loses the race. Tearing down here would set started=false and kill the retry before
      // SND's close ever reached tryOtherWsPrefix(). Let SND drive it; this close means nothing
      // until the server has actually spoken to us.
      if (this.canSwapWsPrefix()) return;
      this.onSocketDrop(ev?.reason ?? '');
    };
  }

  // ── binary frame dispatch ───────────────────────────────────────────────
  // KiwiSDR sends EVERYTHING as binary WebSocket frames, each prefixed with a
  // 3-char ASCII tag ('MSG'/'SND'/'W/F'/'EXT'). MSG carries the text control
  // plane (audio_rate, sample_rate, badp, too_busy …) — it is NOT a text frame.
  private onBinaryFrame(buf: Uint8Array, stream: 'SND' | 'W/F'): void {
    // The server has spoken → the URL dialect was right, so stop second-guessing it. From here a
    // close is a real event and must be reported as one, never retried at a different URL.
    this.sawServerMsg = true;
    this.variantConfirmed = true;      // it answered on this prefix — the dialect is now a fact
    if (buf.length < 3) return;
    const tag = String.fromCharCode(buf[0], buf[1], buf[2]);
    if (tag === 'MSG') {
      let s = '';
      for (let i = 0; i < buf.length; i++) s += String.fromCharCode(buf[i]);  // latin1
      this.onText(s, stream);
    } else if (tag === 'SND') {
      this.onSndBinary(buf);
    } else if (tag === 'W/F') {
      this.onWfBinary(buf);
    }
    // other tags (EXT/CLI) ignored
  }

  // ── text (MSG) ───────────────────────────────────────────────────────────
  private onText(data: string, stream: 'SND' | 'W/F'): void {
    this.sawServerMsg = true; this.variantConfirmed = true;   // see onBinaryFrame
    this.dbg(stream + ' rx: ' + data.slice(0, 120));
    if (!data.startsWith('MSG')) return;            // CLI / other — ignore
    const body = data.slice(4);                     // skip "MSG "
    for (const tok of body.split(' ')) {
      const eq = tok.indexOf('=');
      if (eq < 0) continue;
      const key = tok.slice(0, eq), val = tok.slice(eq + 1);
      // ★ One MSG carries several keys; a bad `cfg=` must not stop the `audio_rate=` beside it.
      guard(stream === 'SND' ? 'kiwi-snd' : 'kiwi-wf', 'msg:' + key.slice(0, 24),
            () => this.onMsg(key, val, stream));
    }
  }

  private onMsg(key: string, val: string, stream: 'SND' | 'W/F'): void {
    switch (key) {
      case 'audio_rate': {
        const r = parseInt(val, 10) || 12000;
        this.sndSend(`SET AR OK in=${r} out=44100`);
        // audio_rate is a server MSG → auth has been processed; (re)assert the
        // RX params here too so audio starts even if the 150 ms tick raced auth.
        if (stream === 'SND') this.sendRxParams();
        break;
      }
      case 'sample_rate': {
        const f = parseFloat(val);
        if (Number.isFinite(f) && f > 1000) this.trueAudioRate = f;
        break;
      }
      // Where this KiwiSDR's owner wants you to start. Kiwi ships its whole public config to the
      // browser as `cfg=<url-encoded JSON>`, and its OWN client reads the landing spot from it
      // (kiwi_get_init_settings(), web/openwebrx/openwebrx.js):
      //
      //     init_f    = ext_get_cfg_param('init.freq', init_f)     // kHz, Kiwi's fallback 7020
      //     init_mode = ext_get_cfg_param('init.mode', 'lsb')
      //
      // ★ init.freq IS IN kHz, not Hz — the Kiwi client works in kHz throughout. Reading it as Hz
      //   lands every connection near DC and reads as a tuning bug rather than a units bug.
      case 'cfg': {
        if (!this.allowServerDefault || this.adoptedDefaults) break;
        this.adoptedDefaults = true;
        let ini: { freq?: unknown; mode?: unknown } | undefined;
        try {
          ini = (JSON.parse(decodeURIComponent(val)) as { init?: typeof ini }).init;
        } catch { break; }
        if (!ini) break;
        let changed = false;
        if (typeof ini.freq === 'number' && ini.freq > 0) {
          const hz = Math.round(ini.freq * 1000);
          if (!this.rxBw || hz <= this.rxBw) { this.freq = hz; this.viewCenter = hz; changed = true; }
        }
        // Kiwi's bare "cw" carries no sideband and its UI treats it as CW-upper. Anything we don't
        // recognise is left alone rather than guessed at.
        if (typeof ini.mode === 'string') {
          const m = (ini.mode.toLowerCase() === 'cw' ? 'cwu' : ini.mode.toLowerCase()) as SDRMode;
          if (m in KIWI_MODE) {
            this.mode = m; this.bwLow = KIWI_MODE[m].lo; this.bwHigh = KIWI_MODE[m].hi; changed = true;
          }
        }
        // We already asserted the caller's tune at handshake, so the server must be told again —
        // and the screen, or the readout shows one frequency while the audio plays another.
        if (changed) { this.sendDemod(); this.cb.onStatus(this.getStatus()); }
        break;
      }
      case 'bandwidth': {
        const bw = parseFloat(val);
        if (Number.isFinite(bw) && bw > 1000) {
          this.rxBw = bw;
          (this.caps as any).freqRange = [0, bw];
          if (!this.viewInit) { this.viewCenter = bw / 2; this.viewBw = bw; }
        }
        break;
      }
      case 'wf_setup':
        if (!this.wfReady) { this.wfReady = true; this.sendZoom(); }
        break;
      case 'audio_adpcm_state': {
        const [idx, prev] = val.split(',').map(Number);
        if (Number.isFinite(idx) && Number.isFinite(prev)) this.audioDec.setState(idx, prev);
        break;
      }
      case 'too_busy':
        // ★★★ `too_busy` IS ALWAYS A REJECTION — the VALUE IS NOT A FLAG. Read from Kiwi's own
        // client (2026-07-31):
        //     function kiwi_too_busy(rx_chans) {
        //       var s = 'Sorry, the KiwiSDR server is too busy right now ('+rx_chans+' users max)…';
        //       kiwi_show_msg(s); }
        // The parameter is the CHANNEL COUNT FOR THE MESSAGE TEXT. The browser shows the busy
        // dialog for any value, including 0.
        //
        // ★★ The old comment here claimed "too_busy=0 is a NORMAL status ('you are NOT too busy')
        // that healthy Kiwis broadcast". That was a mis-inference, and it is why receivers could
        // admit us, stream for ten seconds and then cut with no explanation: THE SERVER WAS SAYING
        // WHY AND WE WERE DISCARDING IT because the number was zero. Reproduced 2026-07-31 against
        // two different receivers — `too_busy=0` then a server-side close 0.3 s later, every time.
        //
        // ★★★ BUT DO NOT SIMPLY INVERT IT. The old behaviour was introduced because acting on
        // too_busy=0 produced FALSE "server full" reports on receivers that then worked fine. So
        // this ARMS rather than fires: remember that the server said it, and let the CLOSE decide.
        // If the socket closes soon after, we explain the drop; if it does not, nothing is claimed.
        // ★ Belt and braces — a wrong "server is busy" is a bad message, but an unexplained
        // disconnect is a worse one, and this way neither can happen on a guess.
        this.dbg('too_busy=' + val + ' → armed');
        this.tooBusyAt = Date.now();
        noteUnhandled('kiwi', `too_busy=${val} (rejection armed)`);
        if (val !== '0' && val !== '') {
          this.started = false;
          this.cb.onServerBusy?.();
        }
        break;
      case 'ip_limit':
        // ★ THE DAILY PER-IP TIME LIMIT — the real cause of "it lets us in, then kicks us after a
        // few seconds". Owners set `ip_limit_mins` (verified on a live receiver: 25 minutes a day);
        // once your IP has spent it, the server still ACCEPTS you and then ends the session almost
        // immediately. On the wire that is indistinguishable from a flaky connection, so without
        // this we reconnected forever and blamed the link. It's a rule, not a fault.
        this.started = false;
        if (!this.errorShown) {
          this.errorShown = true;
          this.cb.onError('You’ve used this KiwiSDR’s daily time allowance for your connection — the owner limits how long each listener gets per day. It’ll let you back in tomorrow. Try another KiwiSDR in the meantime.');
        }
        break;
      case 'badp':
        // 0 = sign-in OK. Non-zero = the server rejected the sign-in itself. It can't tell us
        // WHY on the wire, but it's always one of: the owner set a private listen PASSWORD we
        // don't have; the owner only allows their own WEB PAGE and blocks apps; or a slot/IP
        // limit. All are owner settings, not an app fault — say so in plain English (and NOT via
        // the UberSDR bypass-password box, which can't touch any of these; see SDRScreen.onError).
        // Guard on errorShown: badp arrives on BOTH the SND and W/F sockets, so without this it
        // fired onError (a native Alert) twice — two stacked alerts, the second lost when the
        // first navigates back. One refusal, one message.
        // ★★ DO NOT NAME ONE CAUSE. The comment above lists THREE things badp can
        // mean and admits the wire cannot tell them apart — yet the old copy
        // asserted "password-protected" as fact. Disproved directly: the same
        // receiver was serving Stuart's Mac in Safari, with no password, at the
        // moment the app was told this (2026-07-26). The likeliest cause there was
        // a SECOND CONNECTION FROM THE SAME ADDRESS — his Mac already had the
        // session — which the old wording could never have led anyone to.
        //
        // ★ Naming the wrong cause is worse than naming none: it sends the user
        // hunting for a password that does not exist. List what it can be, put
        // the checkable one first, and let them rule them out.
        // (Guard on errorShown: badp arrives on BOTH sockets, and a socket close
        // may also fire — one refusal, one message.)
        if (val !== '0' && !this.errorShown) {
          this.errorShown = true;
          this.dbg('badp=' + val);
          this.cb.onError('This KiwiSDR refused the sign-in, without saying why. Usually one of: another device on your network is already using it (KiwiSDRs often allow one listener per address); the owner has set a listen password; or they only allow their own web page. Check you are not connected elsewhere, then try another KiwiSDR.');
        }
        break;
      case 'version_maj': this.verMaj = val; this.emitServerInfo(); break;
      case 'version_min': this.verMin = val; this.emitServerInfo(); break;
      case 'redirect':
        this.dbg('redirect ' + val);   // proxy.kiwisdr.com hop — TODO follow if needed
        break;
      // ★★★ EVERYTHING ELSE — LOGGED, NOT DROPPED IN SILENCE.
      //
      // Kiwi sends a great deal we do not handle, and ignoring it quietly has already cost us:
      //   • Some receivers boot us after ~30 SECONDS and we still cannot say why. It is NOT the
      //     keepalive (we send `SET keepalive` at 1 Hz on both sockets and `SET ident_user` early),
      //     so it is something the server says that we throw away.
      //   • Kiwi publishes a LIVE remaining-time counter and an acknowledgement we could send —
      //     `rn` (seconds left) and `rt` (1 = inactivity, else the 24-hour limit), answered with
      //     `SET inactivity_ack`. We only found that by reading their JavaScript, and we still do
      //     not know which message carries it. THIS LOG IS HOW WE FIND OUT: connect, wait, read.
      // ★ Known-but-unhandled names seen in kiwisdr.min.js: exclusive_use, monitor, wb_only,
      //   camp/camping, password_timeout, no_reopen_retry, inactivity_timeout, tlimit_exempt_by_pwd.
      // ★★ Cheap by design — this goes through dbg(), which is the in-app debug surface on a
      // release build, where the reports that matter actually come from.
      default: {
        const line = `unhandled MSG ${key}=${val.slice(0, 80)} (${stream})`;
        this.dbg(line);
        // ★ dbg() is invisible on a release build; this survives into the diagnostics export, which
        // is the only way a Kiwi drop in the field ever gets explained.
        noteUnhandled('kiwi', line);
        break;
      }
    }
  }

  /** Fire onConnect/resolve once, on the first real frame from either socket. */
  // Server version from MSG version_maj/version_min (e.g. 1 + 900 → "1.900").
  private verMaj: string | null = null;
  private verMin: string | null = null;
  private serverInfoSent = false;
  private emitServerInfo(): void {
    if (this.serverInfoSent || this.verMaj == null || this.verMin == null) return;
    this.serverInfoSent = true;
    this.cb.onServerInfo?.({ name: 'KiwiSDR', version: `${this.verMaj}.${this.verMin}` });
  }

  /** True once we've received a real frame — i.e. the connection actually opened. Lets a socket
   *  close be read as a REFUSAL (never connected) vs a mid-session DROP (was streaming). */
  private everConnected = false;
  /** Set once we've already surfaced a refusal reason (e.g. badp), so a following socket close
   *  doesn't show a second, duplicate message. */
  private errorShown = false;

  private maybeConnected(): void {
    this.everConnected = true;
    if (!this.streamStartedAt) this.streamStartedAt = Date.now();
    if (this._onConnected) { const f = this._onConnected; this._onConnected = null; f(); }
  }

  /** The demod line — sent on EVERY tune/mode/bandwidth change. The Kiwi expects
   *  the FULL `SET mod=… low_cut=… high_cut=… freq=…` (reference doset()); a bare
   *  `SET freq=` is ignored, so tuning silently did nothing.
   *
   *  THROTTLED: the VFO drum fires a demod change per frequency step (dozens/sec);
   *  KiwiSDR has flood protection and KICKS clients that spam SET commands. The
   *  reference throttles via `demodulator_response_time`. We coalesce to ~1 every
   *  DEMOD_MIN_MS with a guaranteed trailing send of the final value. */
  private demodTimer: ReturnType<typeof setTimeout> | null = null;
  private demodPending = false;
  private lastDemodAt = 0;
  private static DEMOD_MIN_MS = 110;

  private sendDemod(): void {
    const since = Date.now() - this.lastDemodAt;
    if (since >= KiwiAdapter.DEMOD_MIN_MS) {
      this.lastDemodAt = Date.now();
      this.sendDemodNow();
    } else {
      this.demodPending = true;
      if (!this.demodTimer) {
        this.demodTimer = setTimeout(() => {
          this.demodTimer = null;
          if (this.demodPending) { this.demodPending = false; this.lastDemodAt = Date.now(); this.sendDemodNow(); }
        }, KiwiAdapter.DEMOD_MIN_MS - since);
      }
    }
  }

  private sendDemodNow(): void {
    const wire = KIWI_MODE[this.mode].mod;
    this.sndSend(`SET mod=${wire} low_cut=${Math.round(this.bwLow)} high_cut=${Math.round(this.bwHigh)} freq=${(this.freq / 1000).toFixed(3)}`);
  }

  /** Send the SND receive params once we know the true rate (per reference order). */
  private sendRxParams(): void {
    this.sendDemod();
    this.sndSend('SET agc=1 hang=0 thresh=-100 slope=6 decay=1000 manGain=50');
    this.sndSend('SET compression=1');
    // (ident_user is now sent EARLY, right after auth in the SND onopen — see there.)
    this.cb.onStatus(this.getStatus());
  }

  // ── audio (SND binary) ─────────────────────────────────────────────────────
  private onSndBinary(buf: Uint8Array): void {
    if (buf.length < 10 || buf[0] !== 0x53 /*S*/ || buf[1] !== 0x4e /*N*/ || buf[2] !== 0x44 /*D*/) return;
    const flags = buf[3];
    const smeter = (buf[8] << 8) | buf[9];                 // BE u16
    const dbm = smeter / 10 - 127;
    this.cb.onSMeter?.(dbm);
    // Track audio-frame inter-arrival → connection meter (stutters space frames out).
    const now = Date.now();
    if (this.lastFrameAt > 0) { this.gapHist.push(now - this.lastFrameAt); if (this.gapHist.length > 40) this.gapHist.shift(); }
    this.lastFrameAt = now;
    this.evalLink();
    this.maybeConnected();

    const offset = (flags & SND_STEREO) ? 20 : 10;
    const payload = buf.subarray(offset);
    if (!payload.length) return;

    let pcm: Int16Array;
    if (flags & SND_COMPRESSED) {
      pcm = this.audioDec.decode(payload);                 // persistent kiwi-flavour state
    } else {
      const little = !!(flags & SND_LITTLE_ENDIAN);
      const n = payload.length >> 1;
      pcm = new Int16Array(n);
      const dv = new DataView(payload.buffer, payload.byteOffset, n * 2);
      for (let i = 0; i < n; i++) pcm[i] = dv.getInt16(i * 2, little);   // network = BE by default
    }
    if (!pcm.length) return;

    const rate = Math.round(this.trueAudioRate);
    if (!this.audioOut.isStarted()) this.audioOut.start(rate, 'reconnect');
    const b64 = bytesToBase64(new Uint8Array(pcm.buffer, pcm.byteOffset, pcm.byteLength));
    this.audioOut.push(b64, rate, 1);
    // Tell the sidecar the dial frequency (when it changes) so FT8 spots get the
    // right RF freq + band — otherwise they sit at the 100 MHz default (no band
    // colour, wrong tune-on-tap). Pushed here so the sidecar is already running.
    // ★★ V12 two servers: a Kiwi playing in the BACKGROUND (its screen away, dualServer.parkBackend) feeds no decoder —
    //   the decoder service belongs to the screen in front, and two servers' audio in one decoder is neither's.
    if (this.audioOut.background) return;
    if (this.lastDecoderFreq !== this.freq) {
      this.lastDecoderFreq = this.freq;
      VibeLocal?.setDecoderFreq?.(this.freq);
    }
    // Also feed the native decoder sidecar (RTTY/WEFAX/SSTV/FT8 on Kiwi audio).
    // No-op natively unless the decoder service is running.
    // ★★ The EXACT rate (sample_rate ≈ 12001.1), not the rounded one the player takes — the decoders
    //    time lines and symbols off it (local_sdr_shim.cpp feedDecoderPcm).
    VibeLocal?.feedDecoderPcm?.(b64, this.trueAudioRate);
  }

  // ── waterfall (W/F binary) ─────────────────────────────────────────────────
  /** The waterfall row handed to onSpectrum — reused frame to frame (see onWfBinary). */
  private rowBuf: Float32Array = new Float32Array(0);

  private onWfBinary(buf: Uint8Array): void {
    if (buf.length < 16) return;
    // bytes 0..3 = tag; u32[1..3] @ offset 4 = x_bin, zoom|flags, seq
    const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
    const zoomFlags = dv.getUint32(8, true);
    const wfFlags = (zoomFlags >> 16) & 0xffff;
    let bins = buf.subarray(16);
    if (wfFlags & WF_COMPRESSED) bins = decodeKiwiWaterfallFrame(bins);
    const n = bins.length;
    if (n < 8) return;

    // u8 → dBm (bin − 255); relative level, the UI auto-ranges absolute scale.
    // ★ ONE ROW BUFFER, REFILLED (2026-10-03 profile: per-frame allocation fed Hermes' GC). Safe because every
    //   reader of onSpectrum's bins finishes with them before the next frame — the waterfall copies into its
    //   jitter pool (framePool.ts) or draws synchronously, the watch and the meters read synchronously — the
    //   same contract the UberSDR / VibeServer clients' reused `bins` have always relied on.
    if (this.rowBuf.length !== n) this.rowBuf = new Float32Array(n);
    const row = this.rowBuf;
    for (let i = 0; i < n; i++) row[i] = bins[i] - 255;

    if (!this.viewInit) { this.viewInit = true; }
    this.maybeConnected();
    this.cb.onSpectrum(row, this.statusForRow(n));
  }

  // ── view / zoom ────────────────────────────────────────────────────────────
  private zoomLevel(): number {
    const z = Math.round(Math.log2(KIWI_FULL_BW / Math.max(1, this.viewBw)));
    return Math.min(Math.max(z, 0), KIWI_MAX_ZOOM);
  }

  /** Snap viewBw to the quantised zoom span and push `SET zoom=z cf=<kHz>`.
   *  Throttled like the demod line — the zoom drum floods the W/F socket. */
  private zoomTimer: ReturnType<typeof setTimeout> | null = null;
  private zoomPending = false;
  private lastZoomAt = 0;

  private sendZoom(): void {
    const z = this.zoomLevel();
    this.viewBw = KIWI_FULL_BW / Math.pow(2, z);          // authoritative snap
    this.cb.onStatus(this.getStatus());                   // UI updates immediately
    const since = Date.now() - this.lastZoomAt;
    if (since >= KiwiAdapter.DEMOD_MIN_MS) {
      this.lastZoomAt = Date.now();
      this.sendZoomNow();
    } else {
      this.zoomPending = true;
      if (!this.zoomTimer) {
        this.zoomTimer = setTimeout(() => {
          this.zoomTimer = null;
          if (this.zoomPending) { this.zoomPending = false; this.lastZoomAt = Date.now(); this.sendZoomNow(); }
        }, KiwiAdapter.DEMOD_MIN_MS - since);
      }
    }
  }

  private sendZoomNow(): void {
    const z = this.zoomLevel();
    this.wfSend(`SET zoom=${z} cf=${(this.viewCenter / 1000).toFixed(3)}`);
  }

  // ── SDRBackend surface ───────────────────────────────────────────────────
  tune(frequency: number, mode?: SDRMode, opts?: { recenter?: boolean }): void {
    this.freq = Math.min(Math.max(frequency, 0), this.rxBw);
    if (mode && mode !== this.mode) { this.setMode(mode); return; }
    this.sendDemod();                     // FULL demod line — bare SET freq is ignored
    // Re-centre the waterfall on the VFO so it stays centred (like UberSDR's
    // server-side zoom). sendZoom() is throttled, so a drum spin won't flood.
    // Only when locked (followVfo) or a discrete jump forces it (opts.recenter).
    if (this.viewInit && (this.followVfo || opts?.recenter)) { this.viewCenter = this.freq; this.sendZoom(); }
    else this.cb.onStatus(this.getStatus());
  }

  setFollowMode(follow: boolean): void { this.followVfo = follow; }

  panSpan(): { loHz: number; hiHz: number; movable: boolean } {
    return { loHz: 0, hiHz: this.rxBw, movable: false };
  }

  syncFrequency(frequency: number, mode?: SDRMode): void {
    this.freq = Math.min(Math.max(frequency, 0), this.rxBw);
    if (mode) this.mode = mode;
    this.cb.onStatus(this.getStatus());
  }

  setMode(mode: SDRMode): void {
    this.mode = mode;
    const p = KIWI_MODE[mode];
    this.bwLow = p.lo; this.bwHigh = p.hi;
    this.sendDemod();
    this.cb.onStatus(this.getStatus());
  }

  setBandwidth(low: number, high: number): void {
    this.bwLow = low; this.bwHigh = high;
    this.sendDemod();
    this.cb.onStatus(this.getStatus());
  }

  // ── Noise filters / blanker (server-side DSP) ──────────────────────────────
  // Exposed as DSP filter descriptors so they reuse the same menu UI as the
  // UberSDR server DSP. Kiwi has 3 noise-filter algos + the noise blanker, each
  // with its own params; we map a selected filter+params to its SET nr/nb seq.
  // Param order in each descriptor == Kiwi's `param=` index.
  static readonly DSP_FILTERS = [
    { name: 'Spectral NR', params: [
      { name: 'gain',       type: 'float', min: '-30',    max: '30',  default: '0'    },
      { name: 'alpha',      type: 'float', min: '0.90',   max: '0.99', default: '0.95' },
      { name: 'active_snr', type: 'int',   min: '2',      max: '30',  default: '30'   },
    ] },
    { name: 'WDSP Denoise', params: [
      { name: 'taps',    type: 'int', min: '16', max: '128', default: '64' },
      { name: 'delay',   type: 'int', min: '2',  max: '128', default: '16' },
      { name: 'gain',    type: 'int', min: '1',  max: '20',  default: '10' },
      { name: 'leakage', type: 'int', min: '1',  max: '23',  default: '7'  },
    ] },
    { name: 'LMS Denoise', params: [
      { name: 'delay', type: 'int',   min: '1',      max: '200', default: '1'    },
      { name: 'beta',  type: 'float', min: '0.0001', max: '0.15', default: '0.05' },
      { name: 'decay', type: 'float', min: '0.90',   max: '1.0', default: '0.98' },
    ] },
    { name: 'Noise Blanker', params: [
      { name: 'gate',      type: 'int', min: '100', max: '5000', default: '100' },
      { name: 'threshold', type: 'int', min: '0',   max: '100',  default: '50'  },
    ] },
  ];
  private static readonly NR_ALGO: Record<string, number> = {
    'WDSP Denoise': 1, 'LMS Denoise': 2, 'Spectral NR': 3,
  };

  private dspEnabled = false;
  private dspFilter  = 'Spectral NR';
  private dspParams: Record<string, string> = {};

  /** Apply the selected noise filter / blanker (enabled + filter + params). */
  setDsp(enabled: boolean, filter: string, params: Record<string, string>): void {
    this.dspEnabled = enabled;
    this.dspFilter  = filter || this.dspFilter;
    this.dspParams  = { ...params };
    this.applyDsp();
  }
  setDspFilter(filter: string, params: Record<string, string>): void {
    this.dspFilter = filter;
    this.dspParams = { ...params };
    this.applyDsp();
  }
  setDspParams(params: Record<string, string>): void {
    this.dspParams = { ...params };
    this.applyDsp();
  }

  private applyDsp(): void {
    const desc = KiwiAdapter.DSP_FILTERS.find(f => f.name === this.dspFilter);
    const isNB = this.dspFilter === 'Noise Blanker';
    if (!this.dspEnabled || !desc) {
      // Off: disable both the noise filter and the blanker.
      this.sndSend('SET nr algo=0'); this.sndSend('SET nr type=0 en=0');
      this.sndSend('SET nb algo=0'); this.sndSend('SET nb type=0 en=0');
      return;
    }
    const pval = (name: string, def: string) => {
      const v = this.dspParams[name];
      return (v != null && v !== '') ? v : def;
    };
    if (isNB) {
      this.sndSend('SET nr algo=0'); this.sndSend('SET nr type=0 en=0');   // drop NR
      this.sndSend('SET nb algo=1');                                        // standard blanker
      desc.params.forEach((p, i) => this.sndSend(`SET nb type=0 param=${i} pval=${pval(p.name, p.default)}`));
      this.sndSend('SET nb type=0 en=1');
    } else {
      this.sndSend('SET nb algo=0'); this.sndSend('SET nb type=0 en=0');   // drop blanker
      this.sndSend(`SET nr algo=${KiwiAdapter.NR_ALGO[this.dspFilter] ?? 3}`);
      desc.params.forEach((p, i) => this.sndSend(`SET nr type=0 param=${i} pval=${pval(p.name, p.default)}`));
      this.sndSend('SET nr type=0 en=1');                                  // type 0 = denoiser
    }
  }

  /** Squelch 0–99 (0 = off). Kiwi gates the audio server-side. */
  setSquelch(level: number): void {
    const v = Math.max(0, Math.min(99, Math.round(level)));
    this.sndSend(`SET squelch=${v} param=0`);
  }

  zoom(frequency: number, binBandwidth: number): void {
    this.viewCenter = frequency;
    this.viewBw = Math.max(1, binBandwidth * WF_BINS);
    this.sendZoom();
  }

  pan(frequency: number): void {
    this.viewCenter = frequency;
    this.sendZoom();
  }

  resetView(): void {
    this.viewCenter = this.rxBw / 2;
    this.viewBw = this.rxBw;
    this.sendZoom();
  }

  setRate(_divisor: number): void { /* Kiwi waterfall speed is server-fixed (wf_speed) */ }
  pauseSpectrum(): void { this.wfSend('SET wf_speed=0'); }
  resumeSpectrum(): void { this.wfSend(`SET wf_speed=${this.wfSpeedLever()}`); }

  /** ★★ V12 2026-10-30 THE DATA CONTROL (src/assets/wfSpeedCap.ts — LOW · AUTO · FULL; the speed keys are display only).
   *  Kiwi has no link manager, but it has a rate lever: wf_speed 4 ≈ 23 fps (fast — what we always ask for), 2 ≈ 5 fps
   *  (measured — linkManager.ts LADDERS.kiwi). LOW = wf_speed 2, the 5 fps floor; AUTO and FULL = wf_speed 4 (there is no
   *  controller to adapt with — AUTO is the full rate here). A setter like the link-managed clients' linkMode. */
  private _linkMode: 'full' | 'adaptive' | 'lowData' = 'adaptive';
  private wfSpeedLever(): number { return this._linkMode === 'lowData' ? 2 : 4; }
  get linkMode(): 'full' | 'adaptive' | 'lowData' { return this._linkMode; }
  set linkMode(m: 'full' | 'adaptive' | 'lowData') {
    if (this._linkMode === m) return;
    this._linkMode = m;
    if (this.wfOpened) this.wfSend(`SET wf_speed=${this.wfSpeedLever()}`);
  }
  /** wf_speed 4's measured rate — the base of the waterfall-speed buttons' live numbers. */
  get wfNativeFps(): number { return 23; }

  getStatus(): SDRStatus {
    return this.statusForRow(this.viewInit ? WF_BINS : 0);
  }
  getView(): SDRStatus { return this.getStatus(); }

  private statusForRow(bins: number): SDRStatus {
    const bw = this.viewInit ? this.viewBw : this.rxBw;
    return {
      frequency: this.freq, mode: this.mode,
      bandwidthLow: this.bwLow, bandwidthHigh: this.bwHigh,
      binCount: bins, binBandwidth: bw / Math.max(1, bins || WF_BINS),
      centerHz: this.viewInit ? this.viewCenter : this.rxBw / 2,
      bwHz: bw,
    };
  }

  // ── teardown ────────────────────────────────────────────────────────────
  destroy(): void {
    this.started = false;
    this.stopKeepalive();
    // The handshake timeout is a field now (the dialect retry re-arms it), so it has to be
    // cleared here or a torn-down adapter still rejects its dead promise 12 s later.
    if (this.handshakeTimer) { clearTimeout(this.handshakeTimer); this.handshakeTimer = null; }
    if (this.audioOut.isStarted()) { this.audioOut.stop(); this.lastDecoderFreq = -1; }
    this.closeSocket('sndWs');
    this.closeSocket('wfWs');
  }

  /** ★★ V12 two servers: a screen coming back ADOPTS this adapter (dualServer.parkBackend / takeParked) — its session,
   *  sockets and audio carry on, and from here on it reports to the new screen. */
  rebindCallbacks(cb: BackendCallbacks): void { this.cb = cb; }
  /** ★★ V12 two servers: the pairing ended this side — its audio stops now and never starts again (SDRBackend). */
  detachAudio(): void { this.audioOut.detach(); }

  /** Pause-disconnect: drop the sockets but keep the native audio session. */
  disconnectSocket(): void {
    this.started = false;
    this.stopKeepalive();
    this.closeSocket('sndWs');
    this.closeSocket('wfWs');
  }

  private closeSocket(which: 'sndWs' | 'wfWs'): void {
    const ws = this[which]; this[which] = null;
    if (ws) { try { ws.onclose = null; ws.onerror = null; ws.close(); } catch {} }
  }

  private stopKeepalive(): void {
    if (this.keepalive) { clearInterval(this.keepalive); this.keepalive = null; }
    if (this.demodTimer) { clearTimeout(this.demodTimer); this.demodTimer = null; }
    if (this.zoomTimer) { clearTimeout(this.zoomTimer); this.zoomTimer = null; }
  }

  /** Score the link 0–3 bars from audio-frame timing (median-relative, like OWRX). */
  private evalLink(): void {
    let q: 0 | 1 | 2 | 3;
    if (this.sndWs?.readyState !== WebSocket.OPEN) { q = 0; }
    else {
      const now = Date.now(), h = this.gapHist;
      let med = 150;
      if (h.length >= 5) { const s = [...h].sort((a, b) => a - b); med = s[s.length >> 1]; }
      let stalls = 0;
      for (let i = 0; i < h.length; i++) if (h[i] > med * 2.5 + 60) stalls++;
      const starving = this.lastFrameAt > 0 && now - this.lastFrameAt > Math.max(2000, med * 4);
      if (now - this.connectedAt < 4000 && h.length < 5) q = 2;
      else if (stalls >= 3 || starving) q = 1;
      else if (stalls >= 1) q = 2;
      else q = 3;
    }
    if (q !== this.lastLink) { this.lastLink = q; this.cb.onLink?.(q); }
  }

  private onSocketDrop(closeReason: string = ''): void {
    if (!this.started) return;        // our own close() / already torn down
    this.started = false;
    // Fully tear down: a half-open connection (one socket wobbled closed on flaky
    // cellular while the other kept streaming) was leaving audio playing after the
    // 'lost' card — and even after navigating back. Close BOTH + stop native audio.
    this.stopKeepalive();
    this.closeSocket('sndWs');
    this.closeSocket('wfWs');
    if (this.audioOut.isStarted()) { this.audioOut.stop(); this.lastDecoderFreq = -1; }
    this.cb.onLink?.(0);
    this.cb.onDisconnect();
    if (!this.everConnected) {
      // Closed BEFORE we ever received a frame = a REFUSAL, not a mid-session drop. Blocked Kiwis
      // usually just hang up with no `badp` MSG — so the ONLY thing we can report is the WebSocket
      // close reason, IF the server bothered to send one (most don't). Be honest either way, and
      // skip if badp already explained it.
      if (!this.errorShown) {
        this.errorShown = true;
        const reason = String(closeReason ?? '').trim();
        // A WebSocket-HANDSHAKE failure (invalid accept, redirect, 30x/401/403) means the server
        // didn't open a data socket at all — it bounced us to its own web page. That's the
        // "only allows its own web interface" block, and compatibility mode is exactly the fix,
        // so say so in plain English rather than dumping the raw protocol string on the user.
        const handshakeBlock = /sec-websocket|websocket|handshake|redirect|30[12]|\b40[13]\b|forbidden|moved/i.test(reason);
        // ★★ NAME THE RADIO IN FRONT OF THEM. Every one of these read "This KiwiSDR…", which is
        // wrong on a Web-888 — and worse than wrong when the receiver is the user's own, because
        // the reasonless-close branch below accuses its owner of blocking us. That branch is
        // exactly what a mismatched URL dialect used to look like (see tryOtherWsPrefix); now
        // that we retry the other dialect first, reaching here really does mean the receiver hung
        // up on us — but it still has to say WHICH receiver.
        const what = this.label();
        // ★★ NOT REACHED IS NOT REFUSED (2026-10-07). "Connection refused" / "timed out" / "could not
        //    connect" are the PHONE's network errors, surfaced as the close reason: the receiver never
        //    saw us, so "This KiwiSDR closed the connection" blamed it for something it did not do. The
        //    commonest cause was ours — a portless proxy.kiwisdr.com address (utils/kiwiProxy.ts).
        const unreachable = /connection refused|refused|timed out|could not connect|couldn.t connect|network is unreachable|host is down|no route to host|not connected to the internet|cannot find host|could not be found/i.test(reason);
        this.cb.onError(
          unreachable
            ? `Couldn’t reach this ${what} (${this.wsBase.replace(/^wss?:\/\//, '')}) — it may be offline, or its address has changed. Try again later or pick another receiver.`
          : handshakeBlock
            ? `This ${what} wouldn’t open a data connection for the app — it sent us to its own web page instead. Many owners only allow their own web interface. Use “Open in compatibility mode” below to listen via the receiver’s web page, or try another receiver.`
          : reason
            ? `This ${what} closed the connection: “${reason}”. Try another receiver, or use UberSDR or OpenWebRX.`
            : `This ${what} closed the connection without giving a reason — most likely it only allows its own web page and blocks apps like VibeSDR. Try another receiver, or use UberSDR or OpenWebRX.`);
      }
    } else if (this.streamedFor() < 20000 && !this.errorShown) {
      // ★ ADMITTED, STREAMED, THEN CUT IN SECONDS — a receiver enforcing a limit, not a lost link.
      // MEASURED 2026-07-22 against both of one owner's KiwiSDRs: audio flowed normally, then a
      // silent close at ~10s every time, with NO badp, NO too_busy, NO close reason. Byte-identical
      // handshakes succeeded for 2 minutes earlier the same morning, so it is not what we send —
      // it is server-side state about our IP (both boxes run ip_limit_mins=25).
      //
      // Reported as a genuine mid-session loss it reads as "VibeSDR is broken"; it isn't, and no
      // amount of reconnecting will help. Say what it is and send them elsewhere.
      this.errorShown = true;
      // ★ DO NOT ASSERT A CAUSE WE CANNOT SEE. This branch fires when the server
      // closes with NO reason given, so "you have used your daily allowance" is a
      // GUESS — and a wrong one when the user has not touched a KiwiSDR in days
      // and several receivers do it at once (Stuart, 2026-07-26). Naming the
      // wrong cause sends people off to fix something that was never the problem.
      // Say what we observed, offer the possibilities, and be clear it is the
      // receiver's decision rather than their connection.
      // ★★★ …EXCEPT WHEN IT DID SAY WHY. If `too_busy` arrived just before the close, that IS the
      // explanation, and the honest message names it. This is the whole point of arming rather than
      // ignoring: the receiver told us, and until 2026-07-31 we threw it away because the value
      // happened to be 0. An unexplained boot is what made this maddening to diagnose; an explained
      // one is just a busy receiver.
      if (this._tooBusyClose()) {
        this.cb.onError(`This ${this.label()} reported that it is too busy and closed the session. Its channels are in use, or the owner reserves them — it is the receiver’s decision, not a problem with your connection. Try another, or come back later.`);
        return;
      }
      this.cb.onError(`This ${this.label()} accepted us and then closed the session after a few seconds, without saying why. That is the receiver’s decision, not a problem with your connection — owners variously cap daily listening time per address, allow only their own web page, or reserve slots. Try another receiver; this one may let you back in later.`);
    } else {
      // Was streaming for a while, then dropped — a genuine mid-session loss.
      this.cb.onServerLost?.();
    }
  }

  // ── helpers ────────────────────────────────────────────────────────────────
  private sndSend(s: string): void { try { if (this.sndWs?.readyState === WebSocket.OPEN) { if (s !== 'SET keepalive') this.dbg('SND tx: ' + s); this.sndWs.send(s); } } catch {} }
  private wfSend(s: string): void { try { if (this.wfWs?.readyState === WebSocket.OPEN) { if (s !== 'SET keepalive') this.dbg('WF tx: ' + s); this.wfWs.send(s); } } catch {} }
  /* ★ console.log is NOT free in a release build — it still crosses to the native logger — and this
   *  is called for EVERY text message on both sockets (onText). The in-app debug surface (onDbg)
   *  and the diagnostics export (noteUnhandled) are what a field report reads; the console is for
   *  a developer at a Metro terminal. */
  private dbg(m: string): void { if (__DEV__) console.log('[kiwi] ' + m); this.cb.onDbg?.('[kiwi] ' + m); }
}
