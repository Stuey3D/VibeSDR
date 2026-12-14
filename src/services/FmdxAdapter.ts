/**
 * FmdxAdapter — FM-DX Webserver (TEF668x / XDR-F1HD hardware tuners) behind the
 * SDRBackend contract. v7. Protocol per briefs/BRIEF-fmdx-backend-adapter.md, verified
 * against NoobishSVK/fm-dx-webserver.
 *
 * Model: a SINGLE SHARED hardware tuner — every user hears the same frequency,
 * tuning is global (see plan §2g). Server does demod + RDS decode; there is NO
 * waterfall/FFT and no client DSP. Control + whole-state JSON over `wss://…/text`;
 * audio is MP3-over-WS decoded natively (VibePowerModule.startFmdxAudio → the
 * FmdxMp3Decoder path). Because there's no spectrum, the waterfall side of the
 * SDRBackend surface is stubbed; the tuner screen consumes onFmdxState.
 */

import type { SDRMode, SDRStatus } from './UberSDRClient';
import type {
  SDRBackend, BackendCallbacks, BackendCapabilities, BackendKind, FmdxState,
} from './SDRBackend';
import { NativeModules } from 'react-native';
import { FMDX_TUNE_LO, FMDX_TUNE_HI } from '../constants/fmBand';
import { FMDX_AM_TOP } from '../utils/fmdxBands';
import { USER_AGENT } from '../constants/version';
import { guard, guardJson, noteFault } from './faultLog';
import { cleanText } from '../utils/safeText';
import { cleanKeepSpacing } from '../utils/cleanLines';
import { toWsUrl } from '../utils/serverUrl';

const Vibe = NativeModules.VibePowerModule as {
  startFmdxAudio?: (baseUrl: string) => void;
  stopFmdxAudio?: () => void;
} | undefined;

const FMDX_CAPS: BackendCapabilities = {
  profiles:       false,
  serverSideZoom: false,   // no waterfall at all
  smeter:         'message',
  // The receiver's full sweep, NOT the ITU-R1 band. An FM-DX server exposes its
  // tuning range nowhere machine-readable (see constants/fmBand.ts — it is not in
  // /static_data, /api or the /text payload), so the old 87.5 floor here was a
  // guess that locked users out of OIRT, the Japanese band and any server parked
  // below 87.5. Overshooting an owner's limit is safe: the server drops the
  // command silently rather than retuning.
  freqRange:      [FMDX_TUNE_LO, FMDX_TUNE_HI],
  chat:           true,    // /chat WS — vital on a shared tuner ("can I retune?")
  serverNR:       false,
  maxBandwidth:   { default: 100_000, wfm: 100_000 },
};

/** ws(s) URL for a given path from an http(s) base. */
function wsUrl(base: string, path: string): string {
  // ★ wss follows the scheme, never the port — utils/serverUrl.ts (GitHub #52).
  return toWsUrl(base) + path;
}

/** Reopen ladder for a dropped /text socket — see scheduleTextReconnect. */
const FMDX_RETRY_CAP_MS  = 30_000;
const FMDX_MAX_RETRIES   = 8;      // ~2 minutes of trying, then stop and say so

export class FmdxAdapter implements SDRBackend {
  readonly kind: BackendKind = 'fmdx';
  readonly caps: BackendCapabilities = FMDX_CAPS;
  readonly uuid: string;

  private base: string;
  private cb: BackendCallbacks;
  private ws: WebSocket | null = null;
  private chatWs: WebSocket | null = null;
  private audioStarted = false;
  private destroyed = false;

  // Latest known state (server is authoritative on a shared tuner).
  private freq = 95_000_000;         // Hz — adopted from the server's first frame
  private lastState: FmdxState | null = null;
  private eqOn = false;
  private imsOn = false;
  private textGen = 0;
  private textReconnectTimer: ReturnType<typeof setTimeout> | null = null;
  /** Consecutive failed reopen attempts — drives the backoff below. Reset on a
   *  socket that actually opens. */
  private textRetries = 0;
  private paused = false;            // power-saving pause — suppress auto-reconnect
  private deepLinkFreq?: number;

  constructor(baseUrl: string, uuid: string, callbacks: BackendCallbacks) {
    this.base = baseUrl.replace(/\/+$/, '');
    this.uuid = uuid;
    this.cb = callbacks;
  }

  connect(frequency?: number, _mode?: SDRMode): Promise<void> {
    // NB: we do NOT auto-tune on connect — the tuner is shared; we adopt the
    // server's current frequency and only retune on explicit user action.
    // `frequency` (e.g. from a deep link) is applied after the first state frame.
    this.deepLinkFreq = frequency;
    return new Promise((resolve, reject) => this.openTextWs(resolve, reject));
  }

  /** Open (or reopen) the /text control socket. Transient drops — backgrounding,
   *  audio route changes (AirPods removed), network blips — auto-reconnect
   *  silently rather than surfacing a "server stopped responding" banner. */
  private openTextWs(onOpen?: () => void, onErr?: (e: Error) => void): void {
    this.textGen++;
    const gen = this.textGen;
    let ws: WebSocket;
    // ★ Identify ourselves — see USER_AGENT. An operator must be able to see who
    //   is on their receiver and block us by name if they want to.
    try { ws = new (WebSocket as any)(wsUrl(this.base, '/text'), null,
                                      { headers: { 'User-Agent': `${USER_AGENT} (text)` } }) as WebSocket; }
    catch (e) { onErr?.(e as Error); return; }
    this.ws = ws;

    ws.onopen = () => {
      if (this.textGen !== gen) return;
      this.textRetries = 0;            // a real connection clears the backoff
      this.cb.onConnect();
      this.cb.onLink?.(3);
      this.cb.onChatEnabled?.(true);
      this.openChatWs();
      this.fetchStaticData();
      // Audio is a separate native WS opened from the http base.
      if (!this.audioStarted && !this.audioDetached) { Vibe?.startFmdxAudio?.(this.base); this.audioStarted = true; }
      // Optional deep-link retune, first connect only (shared-tuner: retunes all).
      if (this.deepLinkFreq != null) {
        const f = this.deepLinkFreq; this.deepLinkFreq = undefined;
        setTimeout(() => { if (!this.destroyed) this.tune(f); }, 400);
      }
      onOpen?.();
    };
    /* ★★ The parse and the handler used to share one `catch {}` labelled "keepalive", so a frame
     *  that onFrame choked on vanished as if it were a keepalive. Now only text that is not JSON-
     *  shaped is treated as a keepalive; a JSON frame that will not parse, or one the handler
     *  throws on, is dropped, counted and logged (faultLog) and the next frame is handled. */
    ws.onmessage = (e) => {
      if (typeof e.data !== 'string') return;   // server pushes JSON text
      const t = e.data.trimStart();
      if (!t.startsWith('{') && !t.startsWith('[')) return;   // non-JSON keepalive
      let frame: any;
      try { frame = JSON.parse(t); }
      catch (err) { noteFault('fmdx', 'bad-json', err, `len=${t.length}`); return; }
      guard('fmdx', 'frame', () => this.onFrame(frame));
    };
    ws.onerror = () => { onErr?.(new Error('FM-DX WebSocket error')); };
    ws.onclose = (ev) => {
      if (this.textGen !== gen || this.ws !== ws) return;   // superseded
      this.cb.onLink?.(0);
      this.cb.onDisconnect();
      onErr?.(new Error('FM-DX closed (' + ev.code + ')'));
      if (!this.destroyed) this.scheduleTextReconnect();     // silent auto-reconnect
    };
  }

  /** ★★★ BACKOFF, and a limit. This retried every 2 s for ever, so a server that
   *  was down, full or deliberately refusing us got knocked on twice a minute
   *  indefinitely — from every copy of the app that had it open. That is the
   *  behaviour that makes an operator want to block a client, and an FM-DX
   *  operator asked to do exactly that (FMDX.org Discord, 2026-07-29).
   *  ★ Same shape as the KiwiSDR retry loop we already had to bound — see
   *  kiwi_reconnect_etiquette. 2s, 4, 8, 16, 30, 30 … then stop at FMDX_MAX_RETRIES
   *  and let the user decide, rather than hammering someone else's box for hours. */
  private scheduleTextReconnect(): void {
    if (this.textReconnectTimer || this.destroyed || this.paused) return;
    if (this.textRetries >= FMDX_MAX_RETRIES) {
      // Out of politeness, not defeat: say so instead of retrying silently.
      this.cb.onError?.('Lost the connection to this FM-DX server and it is not coming back. Tap to try again, or pick another server.');
      return;
    }
    const delay = Math.min(FMDX_RETRY_CAP_MS, 2000 * 2 ** this.textRetries);
    this.textRetries++;
    this.textReconnectTimer = setTimeout(() => {
      this.textReconnectTimer = null;
      if (!this.destroyed) this.openTextWs();
    }, delay);
  }

  /** ★★ V12 two servers: a Tuner screen coming back to an FM-DX server that never stopped playing ADOPTS this adapter
   *  (dualServer.parkBackend / takeParked) — the same sockets, the native MP3 audio untouched — and from here on it
   *  reports to the new screen: connected, the chat, and the server's static facts again (they were the old screen's). */
  rebindCallbacks(cb: BackendCallbacks): void {
    this.cb = cb;
    if (this.destroyed) return;
    if (this.ws && this.ws.readyState === WebSocket.OPEN) {
      cb.onConnect();
      cb.onLink?.(3);
      cb.onChatEnabled?.(!!this.chatWs);
      this.fetchStaticData();
    }
  }

  /** ★★ V12 two servers: the pairing ended this side — its audio stops now and is never started again by this adapter,
   *  and its destroy will not stop the main player (which may be the other server's by then). */
  detachAudio(): void {
    if (this.audioStarted) { Vibe?.stopFmdxAudio?.(); this.audioStarted = false; }
    this.audioDetached = true;
  }
  private audioDetached = false;

  destroy(): void {
    this.destroyed = true;
    this.textGen++;                                          // supersede any in-flight socket
    if (this.textReconnectTimer) { clearTimeout(this.textReconnectTimer); this.textReconnectTimer = null; }
    // ★ Drop any queued commands — a disconnected session must not keep firing at
    //   the server after the user has walked away from it.
    if (this.sendTimer) { clearTimeout(this.sendTimer); this.sendTimer = null; }
    this.sendQueue = [];
    if (this.audioStarted) { Vibe?.stopFmdxAudio?.(); this.audioStarted = false; }
    const ws = this.ws; this.ws = null;
    if (ws) { try { ws.onclose = null; ws.close(); } catch {} }
    const cw = this.chatWs; this.chatWs = null;
    if (cw) { try { cw.onclose = null; cw.close(); } catch {} }
  }

  // ── Chat (/chat WS) — shared-tuner coordination ─────────────────────────────
  private openChatWs(): void {
    if (this.chatWs) return;
    let cw: WebSocket;
    try { cw = new (WebSocket as any)(wsUrl(this.base, '/chat'), null,
                                      { headers: { 'User-Agent': `${USER_AGENT} (chat)` } }) as WebSocket; }
    catch { return; }
    this.chatWs = cw;
    cw.onmessage = (e) => {
      if (typeof e.data !== 'string') return;
      // The server sends a 'clientIp' control frame + chat frames {nickname,
      // message, time, admin?, history?}. Render only ones with a message.
      guardJson('fmdx-chat', e.data, (j) => {
        if (j?.type === 'clientIp') return;
        if (j?.message != null) {
          this.cb.onChatMessage?.(cleanText(j.nickname, 32) || '?', cleanText(j.message, 300));
        }
      });
    };
    cw.onclose = () => { this.chatWs = null; };
    cw.onerror = () => {};
  }

  /** ChatDrawer onSend → post to the shared server chat. FM-DX needs no join;
   *  the nickname rides every message (≤32 chars, message ≤255). */
  sendChat(text: string, name: string): void {
    const cw = this.chatWs;
    if (!cw || cw.readyState !== 1) return;
    const payload = JSON.stringify({
      nickname: (name || 'VibeSDR').slice(0, 32),
      message:  String(text).slice(0, 255),
    });
    try { cw.send(payload); } catch {}
  }

  disconnectSocket(): void {
    // Pause: drop the /text socket but leave the native audio session (lock
    // screen card) — matches the OWRX/Kiwi "release" behaviour.
    const ws = this.ws; this.ws = null;
    if (ws) { try { ws.onclose = null; ws.close(); } catch {} }
  }

  /** Power-saving PAUSE — the user stopped listening (lock-screen pause, AirPods
   *  out, Bluetooth off). Fully drop the /text + /chat control sockets (freezes
   *  SNR/RDS) and suppress auto-reconnect, so nothing keeps streaming in the
   *  background draining battery. The native side stops the /audio stream in
   *  parallel. resumeFromPower() (on ▶) reopens everything. This makes FM-DX a
   *  true disconnect-on-pause, like UberSDR — not a mute-in-place. */
  pauseForPower(): void {
    if (this.paused) return;
    this.paused = true;
    this.textGen++;                                        // supersede any in-flight socket
    if (this.textReconnectTimer) { clearTimeout(this.textReconnectTimer); this.textReconnectTimer = null; }
    const ws = this.ws; this.ws = null;
    if (ws) { try { ws.onclose = null; ws.close(); } catch {} }
    const cw = this.chatWs; this.chatWs = null;
    if (cw) { try { cw.onclose = null; cw.close(); } catch {} }
    this.cb.onLink?.(0);
    this.cb.onChatEnabled?.(false);
    this.cb.onDisconnect();
  }

  resumeFromPower(): void {
    if (!this.paused) return;
    this.paused = false;
    // ★ A deliberate resume is a fresh start, not a continuation of the backoff:
    //   the user is here and asking, and the pause may have lasted hours.
    this.textRetries = 0;
    if (!this.destroyed) this.openTextWs();
  }

  // ── Incoming whole-state frame ──────────────────────────────────────────────
  private onFrame(j: any): void {
    // Some frames are for other channels (e.g. plugin data) — require a freq.
    const mhz = parseFloat(j?.freq);
    if (!Number.isFinite(mhz)) return;
    const freqHz = Math.round(mhz * 1e6);
    this.freq = freqHz;

    const rtFlag = String(j?.rt_flag ?? '0') === '1';
    // ★ Off-air text: control/bidi characters replaced one-for-one, spacing kept (cleanKeepSpacing).
    const rt = cleanKeepSpacing(rtFlag ? j?.rt1 : j?.rt0, 64).trim();
    const ps = cleanKeepSpacing(j?.ps, 16).trim();
    const tx = j?.txInfo && typeof j.txInfo === 'object' ? {
      tx:   j.txInfo.tx   != null ? String(j.txInfo.tx)   : undefined,
      city: j.txInfo.city != null ? String(j.txInfo.city) : undefined,
      itu:  j.txInfo.itu  != null ? String(j.txInfo.itu)  : undefined,
      erp:  Number(j.txInfo.erp),
      pol:  j.txInfo.pol  != null ? String(j.txInfo.pol)  : undefined,
      dist: Number(j.txInfo.dist),
      azi:  Number(j.txInfo.azi),
    } : undefined;

    const state: FmdxState = {
      freqHz,
      sig:    Number(j?.sig) || 0,
      stereo: !!j?.st,
      /* ★★ 12-14 (Stuart: a 48.5 dBf station "very flat almost mono … lacks any sparkle" on one server, our NR off) — two
       *  settings ANY listener can change, held for everybody: FORCED MONO (stForced) and the FILTER (bw: the XDR W line, Hz,
       *  0 = auto; an F line's small index is not a width). A narrow filter takes the top and the stereo away. The dial draws
       *  the filter's window (FmdxDial bwKhz) and the Stereo switch shows the server's mono. */
      monoForced: typeof j?.stForced === 'boolean' ? j.stForced : undefined,
      ...(Number(j?.bw) >= 1000 ? { bwKhz: Number(j.bw) / 1000 } : {}),
      rds:    !!j?.rds,
      pi:     String(j?.pi ?? '').replace(/\?/g, '').trim(),
      /* ★★ 12-12 the server's own confidence: fm-dx-webserver marks an unconfirmed PI with '?' (and sends a bare '?' for
       *  none). Only a sure PI asks RadioDNS (radioDnsProg.ts) — the VibeServer TEF's rule. */
      piSure: /^[0-9a-f]{4}$/i.test(String(j?.pi ?? '').trim()),
      ecc:    typeof j?.ecc === 'number' || typeof j?.ecc === 'string' ? j.ecc : undefined,
      ps,
      rt,
      pty:    Number(j?.pty) || 0,
      tp:     !!j?.tp,
      ta:     !!j?.ta,
      af:     Array.isArray(j?.af) ? j.af.map((k: any) => Math.round(Number(k) * 1000)).filter((n: number) => Number.isFinite(n)) : [],
      users:  Number(j?.users) || 0,
      tx,
      countryIso: j?.country_iso ? String(j.country_iso).trim() : undefined,
      eq:  Number(j?.eq)  === 1,
      ims: Number(j?.ims) === 1,
      ant: Number.isFinite(Number(j?.ant)) ? Number(j.ant) : undefined,
    };
    this.eqOn  = state.eq ?? this.eqOn;
    this.imsOn = state.ims ?? this.imsOn;
    this.lastState = state;

    this.cb.onFmdxState?.(state);
    this.cb.onStatus(this.getStatus());
    if (state.sig) this.cb.onSMeter?.(state.sig);   // dBf (tuner labels accordingly)
    // Feed the shared station-name path too (now-playing / VTS).
    // ★ AM (below 30 MHz — the tuner switches by itself, discussion #80) has no RDS to badge.
    const am = freqHz < FMDX_AM_TOP;
    this.cb.onMetadata?.({ stationName: ps || undefined, text: rt || undefined, badge: am ? undefined : 'RDS',
                           stereo: am ? false : state.stereo });
  }

  // ── Control ─────────────────────────────────────────────────────────────────
  /** ★★ RATE LIMIT, matching fm-dx-console's command pump (THROTTLE_MS = 125,
   *  8 commands/sec — src/lib/connection.js `_startCommandPump`). Tuning was
   *  already the gentle case: TunerScreen debounces the drum and the arrow keys
   *  into ONE retune 220 ms after you stop, where console streams one per tick.
   *  But antenna, bandwidth, EQ/IMS and mono went straight out unthrottled, so a
   *  fast hand on those had no limit at all. This is a leaky bucket rather than a
   *  fixed pump: the FIRST command goes immediately (no added latency on the
   *  common single tune) and only a burst is spread out. */
  private lastSendAt = 0;
  private sendQueue: string[] = [];
  private sendTimer: ReturnType<typeof setTimeout> | null = null;
  private static readonly THROTTLE_MS = 125;   // 8/sec, same as console

  private send(cmd: string): void {
    const gap = Date.now() - this.lastSendAt;
    if (!this.sendQueue.length && gap >= FmdxAdapter.THROTTLE_MS) { this.flushSend(cmd); return; }
    this.sendQueue.push(cmd);
    if (this.sendTimer) return;
    const wait = Math.max(0, FmdxAdapter.THROTTLE_MS - gap);
    this.sendTimer = setTimeout(() => { this.sendTimer = null; this.pumpSend(); }, wait);
  }

  private pumpSend(): void {
    const cmd = this.sendQueue.shift();
    if (cmd !== undefined) this.flushSend(cmd);
    if (this.sendQueue.length && !this.destroyed) {
      this.sendTimer = setTimeout(() => { this.sendTimer = null; this.pumpSend(); }, FmdxAdapter.THROTTLE_MS);
    }
  }

  private flushSend(cmd: string): void {
    this.lastSendAt = Date.now();
    const ws = this.ws;
    if (ws && ws.readyState === 1) { try { ws.send(cmd); } catch {} }
  }

  tune(frequency: number, _mode?: SDRMode, _opts?: { recenter?: boolean }): void {
    // T<kHz>. The server clamps to its tuning range and (on a locked tuner)
    // silently ignores — the next state frame reveals the actual frequency.
    const khz = Math.round(frequency / 1000);
    this.freq = frequency;                 // optimistic; server frame confirms
    this.send('T' + khz);
  }

  syncFrequency(frequency: number, _mode?: SDRMode): void { this.freq = frequency; }

  /** Force mono (B1) vs stereo/auto (B0) — the FM-DX "st" button. Helps pull
   *  weak/DX stations out of stereo hiss. */
  forceMono(mono: boolean): void { this.send(mono ? 'B1' : 'B0'); }

  /** cEQ / iMS filters — `G<eq><ims>` two digits, sent together. */
  setEq(on: boolean):  void { this.eqOn = on;  this.send(`G${on ? 1 : 0}${this.imsOn ? 1 : 0}`); }
  setIms(on: boolean): void { this.imsOn = on; this.send(`G${this.eqOn ? 1 : 0}${on ? 1 : 0}`); }
  /** Antenna select — `Z<n>` (only when the server advertises multiple). */
  setAntenna(id: number): void { this.send('Z' + id); }

  /** One-shot /static_data fetch → antenna list + bw-switch capability. */
  private fetchStaticData(): void {
    const base = this.base.replace(/\/+$/, '');
    const url = /^https?:\/\//.test(base) ? base + '/static_data' : 'http://' + base + '/static_data';
    fetch(url, { headers: { 'User-Agent': USER_AGENT } }).then((r) => r.json()).then((j) => {
      if (this.destroyed) return;
      // ant = { enabled, ant1:{enabled,name}, ant2:{...}, … }. Only expose the
      // switch when ant.enabled, and only the individual antennas marked enabled.
      // Keys are antN (1-based); the Z command / `ant` state are 0-based → id=N-1.
      const antennas: { id: number; name: string }[] = [];
      const ant = j?.ant;
      if (ant && typeof ant === 'object' && ant.enabled) {
        for (const k of Object.keys(ant)) {
          if (k === 'enabled') continue;
          const v = (ant as any)[k];
          if (!v || typeof v !== 'object' || v.enabled !== true) continue;
          const m = /(\d+)/.exec(k);
          const id = m ? parseInt(m[1], 10) - 1 : antennas.length;
          antennas.push({ id, name: String(v.name ?? k) });
        }
      }
      // tunerName = where the RECEIVER is. Every txInfo distance is measured from
      // here, so without it "46 km" is a number with no origin.
      const tunerName = j?.tunerName != null ? String(j.tunerName).trim() : undefined;
      const lonN = parseFloat(j?.qthLongitude);
      const lon = Number.isFinite(lonN) && Math.abs(lonN) <= 180 ? lonN : undefined;
      const latN = parseFloat(j?.qthLatitude);
      const lat = Number.isFinite(latN) && Math.abs(latN) <= 90 ? latN : undefined;
      this.cb.onFmdxInfo?.({ antennas, bwSwitch: !!j?.bwSwitch, tunerName, lon, lat });
    }).catch(() => {});
  }

  getStatus(): SDRStatus {
    return {
      frequency:     this.freq,
      // ★ Below 30 MHz the server's tuner is in AM (it switches by itself — discussion #80).
      mode:          this.freq < FMDX_AM_TOP ? 'am' : 'wfm',
      bandwidthLow:  this.freq < FMDX_AM_TOP ? -5_000 : -100_000,
      bandwidthHigh: this.freq < FMDX_AM_TOP ?  5_000 :  100_000,
      binCount:       0,
      binBandwidth:   0,
      centerHz:       this.freq,
      bwHz:           200_000,
    };
  }
  getView(): SDRStatus { return this.getStatus(); }

  /** Latest parsed state, for a screen that mounts after the first frame. */
  getFmdxState(): FmdxState | null { return this.lastState; }

  // ── No-ops: FM-DX has no waterfall / zoom / pan / mode / bandwidth control ──
  setFollowMode(_follow: boolean): void {}
  panSpan(): { loHz: number; hiHz: number; movable: boolean } {
    return { loHz: this.freq, hiHz: this.freq, movable: false };
  }
  setMode(_mode: SDRMode): void {}
  setBandwidth(_low: number, _high: number): void {}
  zoom(_frequency: number, _binBandwidth: number): void {}
  pan(_frequency: number): void {}
  resetView(): void {}
  setRate(_divisor: number): void {}
  pauseSpectrum(): void {}
  resumeSpectrum(): void {}
}
