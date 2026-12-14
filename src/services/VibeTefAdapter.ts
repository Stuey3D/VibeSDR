/**
 * VibeTefAdapter — a VibeServer whose radio is a TEF6686 (hwinfo radio.driver "tef"), behind the SAME contract the FM-DX
 * tuner screen (TunerScreen) already reads: `onFmdxState` / `onFmdxInfo` / `onChatMessage`, tune(), setEq / setIms /
 * forceMono / sendChat (b103, Stuart 12-06: "gets the same screen as it does now for standard FM-DX").
 *
 * ★★ IT IS A VIBESERVER CONNECTION, NOT AN FM-DX ONE: the spectrum socket (no frames ever come — the TEF has no spectrum;
 *    it carries hwinfo, `tef`, `tefRds`, dial, notices), the server's ordinary Opus audio socket (TunerScreen mounts
 *    LocalAudioPlayer for it — and that pump is what carries `tune`, exactly as on the receiver screen), and chat on
 *    /ws/dxcluster (DecoderClient), as SDRScreen does it. The wire is in src/utils/tefVibe.ts.
 * ★ A subclass of VibeServerAdapter through its makeClient door — the protocol, the auth, the listener id, the shared-dial
 *   rules (askBlocked) all stay the VibeServer's own. Nothing here runs for any other radio.
 */
import { VibeServerAdapter } from './VibeServerAdapter';
import { nrLiveShown } from './clientNrMode';
import { VibeServerClient } from './VibeServerClient';
import { DecoderClient } from './DecoderClient';
import type { BackendCallbacks, BackendKind } from './SDRBackend';
import type { SDRMode } from './UberSDRClient';
import { resolveStationIso, receiverIso } from './rdsCountry';
import { antennaOwnerLocked } from '../utils/ownerOnly';
import {
  isTefRadio, parseTefRds, tefAntennas, parseTefStatus, tefFmdxState, tefReach,
  type HzRange, type TefRds, type TefStatus,
  tefReadoutRows, type TefReadoutRow, tefCapsBw, tefControlMsg,
} from '../utils/tefVibe';

/** What the tuner screen needs from the VibeServer that FM-DX never says. */
export interface VibeTefInfo {
  /** The receiver's whole reach (hwinfo ranges) — the screen's "owner limit" evidence: FM 64–108, AM 144 kHz–27 MHz. */
  reach: HzRange | null;
  /** hwinfo ownerOnly lists "tefHw": the receiver's settings (iMS, cEQ, stereo…) are the owner's on this shared dial —
   *  the screen draws no such keys (the server would refuse every press: AGENTS.md, no dead controls). */
  settingsLocked: boolean;
  /** hwinfo `dxLog`: this server keeps a DX log this listener may see. */
  dxLog: boolean;
  /** The radio is no longer a TEF (the owner changed it): the screen should leave. */
  notTef: boolean;
  /** ★★ 12-14 the receiver's filters (Hz, hwinfo fmBw / amBw) — the BANDWIDTH keys (the web's tefBwRow). */
  fmBw: number[];
  amBw: number[];
  /** ★★ 12-14 hwinfo ownerOnly "tefAgc": the RF AGC is the owner's — shown, not settable (the web's agcLocked; an older
   *  server with no list: the owner's, as the web's legacy rule). */
  agcLocked: boolean;
}

class TefVibeClient extends VibeServerClient {
  onTef: ((type: 'tef' | 'tefRds', m: Record<string, unknown>) => void) | null = null;
  protected handleServerMessage(msg: Record<string, unknown>): boolean {
    if (msg.type === 'tef' || msg.type === 'tefRds') { this.onTef?.(msg.type, msg); return true; }
    return super.handleServerMessage(msg);
  }
  /** `{"type":"tef_control", …}` — the receiver's own controls, by name (the web's sendTefControl). */
  tefControl(f: Record<string, unknown>): boolean { return this.sendSpectrum(tefControlMsg(f)); }
  /** ★★★ 103-6 THE TUNE GOES ON THE SPECTRUM SOCKET (Stuart 12-08: "TEF is correctly showing 1 connection … but tuning
   *  commands not working"). On a VibeServer the app's tune door is LocalAudioPlayer: its `frequency` prop changes and the
   *  pump says `tune` (Vibe.sendLocalTune). The client's own tune() hands it to VibePowerModule.sendTuneCommand, which on
   *  iOS writes to the UBERSDR audio socket — absent here, so it is dropped in silence; the receiver screen never notices
   *  because the player's prop carries it. The TEF page pins that prop at 0 (it must never assert a dial), so NOTHING
   *  reached the radio: the Beast logged eq / notch / nbx from the app and not one tune in two hours.
   *  ★ Sent where every other TEF control already goes and arrives: the server reads both sockets through the same
   *    clientFrame (pace, ask before tuning, owner lock) into tefControl. super.tune() still runs first, so every rule on
   *    this side (ask gate, owner lock, the optimistic readout) is unchanged — the tune is said only if it passed them. */
  tune(frequency: number, mode?: SDRMode, opts?: { recenter?: boolean }) {
    const before = this.localTunes;
    super.tune(frequency, mode, opts);
    if (this.localTunes !== before && frequency > 0) this.sendSpectrum({ type: 'tune', frequency, mode: mode ?? (frequency < 30_000_000 ? 'am' : 'wfm') });
  }
}

export class VibeTefAdapter extends VibeServerAdapter {
  /** ★★★ 103-2 the app's TEF page: ELECTRIC NOTCH for this listener (a TEF's plain audio — the phone runs it once the
   *  route is 'client', clientNrMode.ts mainsMessage). The SDR screen reaches the client directly; this page has only us. */
  setMainsNotch(on: boolean, hz?: 50 | 60) { (this.client as unknown as { setMainsNotch: (on: boolean, hz?: 50 | 60) => void }).setMainsNotch(on, hz); }
  readonly kind: BackendKind = 'vibeserver';
  private st: TefStatus | null = null;
  private rds: TefRds | null = null;
  private rdsFreq = 0;
  /** ★★★ 103-2 the Advanced RDS readout's rows (tefVibe.ts tefReadoutRows — the web's renderRds), from the latest state. */
  readoutRows(): TefReadoutRow[] { return tefReadoutRows(this.st, this.rds, this.rdsFreq); }
  /** ★★ 12-11 the server's per-listener NR level in use, riding each TEF status (`nrLive` — the web's tefNrSrv, main.ts
   *  onTefStatus): a TEF sends no `sig`, so the base adapter's sig.nrLive never arrives here. */
  private srvNrLive = NaN;
  private srvNrLiveAt = 0;
  /** ★★ 12-11 ADAPTIVE NR's level in use for the NRxx badge — the web's TEF rule (main.ts nrLevelInUse): this device's own
   *  engine while it reports (VibeClientNrState live; 0 while Adaptive stands aside at full quieting), else the server's
   *  from the TEF status while fresh, else NaN. */
  nrLive(maxAgeMs = 1500): number {
    const c = this.client, now = Date.now();
    const srv = now - this.srvNrLiveAt <= maxAgeMs ? this.srvNrLive : NaN;
    return nrLiveShown(c.nrRouteNow(), c.clientNrLiveAt(), srv, now, maxAgeMs);
  }
  private users = 0;
  private info: VibeTefInfo = { reach: null, settingsLocked: false, dxLog: false, notTef: false, fmBw: [], amBw: [], agcLocked: true };
  private outer: BackendCallbacks;
  private onInfo: (i: VibeTefInfo) => void;
  private chat: DecoderClient;
  private chatJoined = '';
  /** ★★ b103 THE SERVER'S EXTERNAL ANTENNA SWITCH (g_ext, the owner's MQTT relays — radio-independent): hwinfo radio
   *  `antennas` (names), `antenna` (the one selected), `antennaLocked`; chosen with {type:"antenna", antenna:<name>} —
   *  exactly what the receiver screen's ANTENNA section reads and sends (MenuSheet / selectAntenna). A TEF has one
   *  socket of its own and lists none, so with no switch there is no list and no row. */
  private antennas: Array<{ id: number; name: string }> = [];
  private antNow = '';
  private antLocked = false;
  private ownerKeys: Set<string> | null = null;
  private lastInfoKey = '';

  protected makeClient(baseUrl: string, uuid: string, callbacks: BackendCallbacks, password?: string): VibeServerClient {
    return new TefVibeClient(baseUrl, uuid, callbacks, password);
  }

  constructor(radioBase: string, uuid: string, callbacks: BackendCallbacks, onInfo: (i: VibeTefInfo) => void,
              authSuffix = '', password?: string) {
    // ★ The callbacks the VibeServer client calls are wrapped once, before it exists; `self` is filled in after super().
    const ref: { self: VibeTefAdapter | null } = { self: null };
    const wrapped: BackendCallbacks = {
      ...callbacks,
      onSpectrum: () => {},   // never comes — the TEF has no spectrum
      onStatus: () => {},     // the dial is the TEF's own status, not the config's
      onMetadata: () => {},   // `rds` duplicates `tefRds`, which carries more
      onDial: (d) => { const s = ref.self; if (s) { s.users = d.listeners; s.emit(); } },
      onRadioCaps: (caps) => {
        const s = ref.self; if (!s) return;
        s.antennas = tefAntennas(caps);
        s.antNow = typeof (caps as { antenna?: unknown }).antenna === 'string' ? (caps as { antenna: string }).antenna : '';
        s.antLocked = (caps as { antennaLocked?: unknown }).antennaLocked === true;
        s.emit();   // ★ the ANTENNA row's lit key follows the switch's read-back
        s.setInfo({ reach: tefReach(caps) ?? s.info.reach, notTef: !isTefRadio(caps), ...tefCapsBw(caps) });
        s.emitInfo();
      },
      onOwnerOnly: (keys) => {
        const s = ref.self; if (!s) return;
        s.setInfo({ settingsLocked: !!keys && keys.includes('tefHw'), agcLocked: !keys || keys.includes('tefAgc') });
        s.ownerKeys = keys ? new Set(keys) : null;
        s.emitInfo();
      },
      onDxLogOk: (ok) => ref.self?.setInfo({ dxLog: ok }),
      // ★ The server's refusals and terminal answers, said on the screen (its error line) rather than lost.
      onRefused: (why) => { if (why) callbacks.onError(why); },
      onTuneLocked: () => callbacks.onError('Ask before tuning is on — ask in chat before you retune this receiver'),
      onDialRefused: () => callbacks.onError('The owner tunes this receiver'),
      onSessionEnded: () => callbacks.onError('Your listening session on this receiver has ended'),
      onCooldown: (secs) => callbacks.onError(`This receiver asks you to wait ${Math.max(1, Math.round(secs / 60))} min before listening again`),
      onBusy: () => callbacks.onError('This receiver is full — try again shortly'),
      onElsewhere: (radio) => callbacks.onError(`You are already listening to ${radio} on this server`),
      onEvicted: () => callbacks.onError('The owner took this receiver back'),
      onKicked: (banned) => callbacks.onError(banned ? 'Refused by this receiver' : 'Disconnected by the owner'),
    };
    super(radioBase, uuid, wrapped, password, true);
    ref.self = this;
    this.outer = callbacks;
    this.onInfo = onInfo;
    if (authSuffix) this.setAuthSuffix(authSuffix);
    (this.client as TefVibeClient).onTef = (type, m) => {
      if (type === 'tef') {
        const nl = (m as { nrLive?: unknown }).nrLive;
        this.srvNrLive = typeof nl === 'number' && Number.isFinite(nl) ? nl : NaN; this.srvNrLiveAt = Date.now();
        const st = parseTefStatus(m);
        if (!(st.freq > 0)) return;
        this.st = st;
      } else {
        this.rds = parseTefRds(m);
        this.rdsFreq = this.st?.freq ?? 0;
      }
      this.emit();
    };
    // ★ Chat: the VibeServer's room, on /ws/dxcluster with the same PIN proof as the other sockets (DecoderClient).
    this.chat = new DecoderClient(radioBase, uuid, {
      onText: () => {}, onStatus: () => {}, onDot: () => {},
      onChatMessage: (user, text) => callbacks.onChatMessage?.(user, text),
      onChatError: (msg) => { this.chatJoined = ''; callbacks.onError(`Chat: ${msg}`); },
    }, password, authSuffix);
  }

  private setInfo(p: Partial<VibeTefInfo>) {
    const n = { ...this.info, ...p };
    if (JSON.stringify(n) === JSON.stringify(this.info)) return;
    this.info = n;
    this.onInfo(n);
  }

  /** The FM-DX screen's server info — its ANTENNA row reads `antennas` (drawn only with two or more). ★ Empty while the
   *  switch is the owner's (hwinfo ownerOnly "tefHw" / "antenna", or antennaLocked): the server would refuse every
   *  press, so the row is not drawn at all — the same rule as the other TEF keys. */
  private emitInfo() {
    // ★ The receiver screen's own rule (ownerOnly antenna / frontEnd; an older server: antennaLocked). Never signed in here.
    const locked = antennaOwnerLocked(this.ownerKeys, false, this.antLocked);
    const antennas = locked ? [] : this.antennas;
    const key = JSON.stringify(antennas);
    if (key === this.lastInfoKey) return;
    this.lastInfoKey = key;
    this.outer.onFmdxInfo?.({ antennas, bwSwitch: false });
  }

  private emit() {
    if (!this.st) return;
    const s = tefFmdxState(this.st, this.rds, this.rdsFreq, this.users,
                           (ecc, pi) => resolveStationIso(ecc, pi, receiverIso()));
    const ai = this.antennas.find((a) => a.name.toLowerCase() === this.antNow.toLowerCase());
    this.outer.onFmdxState?.({ ...s, ant: ai ? ai.id : -1 });
  }

  connect(): Promise<void> {
    this.chat.subscribeChat();
    // ★ The SHARED-DIAL CONTRACT: arrive on the room's frequency, assert nothing (allowServerDefault, wantTune null).
    return super.connect(undefined, 'wfm', { allowServerDefault: true });
  }
  destroy() {
    try { this.chat.leaveChat(); } catch {}
    this.chat.destroy();
    super.destroy();
  }

  /** The mode follows the band on a TEF (the server picks AM / FM by the frequency); said for the client's own book-keeping. */
  tune(frequency: number) {
    if (!(frequency > 0)) return;
    super.tune(frequency, frequency < 30_000_000 ? 'am' : 'wfm');
  }

  // ── the FM-DX screen's controls, as the TEF's own (tef_control) ──
  setEq(on: boolean)     { (this.client as TefVibeClient).tefControl({ eq: on }); }
  setIms(on: boolean)    { (this.client as TefVibeClient).tefControl({ ims: on }); }
  forceMono(m: boolean)  { (this.client as TefVibeClient).tefControl({ mono: m }); }
  /** ★★ 12-14 the web's tefBwRow / renderControls, the same tef_control fields: the filter (Hz; 0 = AUTO, FM only), the
   *  de-emphasis (50 / 75 µs, 0 = off) and the RF AGC threshold (index 0–3, the owner's). Lit from the receiver's report. */
  setBw(w: number)       { (this.client as TefVibeClient).tefControl({ bw: w }); }
  setDeemph(us: number)  { (this.client as TefVibeClient).tefControl({ deemph: us }); }
  setAgc(i: number)      { (this.client as TefVibeClient).tefControl({ agc: i }); }
  /** The ANTENNA row's key → the external switch, by name (VibeServerWsClient.selectAntenna, as the receiver screen sends it). */
  setAntenna(id: number) {
    const a = this.antennas.find((x) => x.id === id);
    if (a) this.client.selectAntenna(a.name);
  }

  sendChat(text: string, name: string) {
    if (!text || !name) return;
    if (this.chatJoined !== name) { this.chat.joinChat(name); this.chatJoined = name; }
    this.chat.sendChat(text);
  }

  /** Power-saving pause (lock-screen ⏸): the native pump stops its own audio; the control socket goes quiet too. */
  pauseForPower()   { this.pauseSpectrum(); }
  resumeFromPower() { this.resumeSpectrum(); }
}
