/* parity_meter_dump.ts — ★★★ 12-17 the NATIVE signal meter (android/app/src/main/cpp/spectrum/meter_core.cpp) must give
 * the SAME numbers and the SAME text as the JS meter it replaces (Stuart: "preserve the feel … the SNR bar can remain
 * fluid"). This runs the REAL pure modules (constants/meters.ts, sigBar.ts, sigMeterModel.ts, nrBadge.ts, vfoAB.ts,
 * clientNrMode.ts, vibeSquelch.ts) through a line-for-line copy of SDRScreen.tsx onSpectrum's meter block (L10790–11178,
 * each step cites its line), the `sig` handler (VibeServerWsClient.ts L2944–2967) and its readers (VibeServerAdapter.ts
 * L243–282, VibeServerWsClient.ts L1101–1107), the scaled bus (ControlsBar.tsx useScaledMeterBus L1950–1963), the mode
 * box's reading (useModeReading L1396–1431) and the NR badge (SDRScreen L2652–2668, L5424), over thousands of generated
 * frames per backend, and writes every input and output as NDJSON; test_meter_core.cpp replays the inputs through the
 * C++ and compares every field.
 *
 * Deliberate differences, ported as the NATIVE rule here so the comparison is exact (meter_core.h explains each):
 *   · pacedSignalEmit is not modelled — natively each frame is stepped as it arrives, the renderer samples on its link;
 *   · the reading's ≤ 10 changes/s pacing is frame-quantised (shown at the first emit ≥ 100 ms after the last change,
 *     where the JS used a trailing timer);
 *   · the NR badge's hysteresis runs per frame on time (the JS polled every 250 ms);
 *   · the AUTO SQUELCH tracker is another module — both sides run the SAME stand-in hook (an EMA + margin) to prove the
 *     hook point: the threshold it returns is drawn exactly where the JS drew `decide`.
 * Run: node --no-warnings scripts/parity_meter_dump.ts <out.ndjson>
 */
import * as fs from 'fs';
import { formatReading, meterReading, scaleMeterValues, makeScaledMeterState, sqlClosedOf, type MeterUnit } from '../src/constants/meters.ts';
import { peakStep, ovlEdgeDb, snrOvlEdge, SIG_BAR_ADC_OVL_HOLD_MS, type SigBarMap } from '../src/constants/sigBar.ts';
import {
  barPos, barMapFor, backendHasSnr, levelPos, meterBackendOf, sqlClosed, sqlGateOf, sqlIsOn, sqlPos, sqlReadout,
  S_BAR_TOP_DB, type MeterBackend, type MeterFrame,
} from '../src/constants/sigMeterModel.ts';
import { nrBadgeText } from '../src/constants/nrBadge.ts';
import { nrLevelOfReport } from '../src/services/vfoAB.ts';
import { nrLiveShown } from '../src/services/clientNrMode.ts';
import { vsSqlOn } from '../src/services/vibeSquelch.ts';

const outPath = process.argv[2] ?? 'meter_parity.ndjson';
const out = fs.createWriteStream(outPath);
const line = (o: Record<string, unknown>) => out.write(JSON.stringify(o, (_k, v) => (typeof v === 'number' && !Number.isFinite(v) ? null : v)) + '\n');

// deterministic noise
let seed = 0x5eed1217;
const rnd = () => { seed |= 0; seed = (seed + 0x6D2B79F5) | 0; let t = Math.imul(seed ^ (seed >>> 15), 1 | seed); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
const gauss = () => { let s = 0; for (let i = 0; i < 6; i++) s += rnd(); return s - 3; };
const r1 = (v: number) => Math.round(v * 10) / 10;   // the server's %.1f

// ── the config JS pushes (__vibeMeterConfig — flat keys, the same names meter_core reads) ──
interface Cfg {
  isLocal: boolean; isKiwi: boolean; isOwrx: boolean; icom: boolean; signalMode: 'snr' | 'smeter' | 'dbfs';
  visualGain: number; hwSquelch: number; kiwiSq: number; owrxSq: number; snrSq: number;
  sqlDragging: boolean; sqlAuto: boolean; sqlBAuto: boolean; autoMargin: number;
  abOn: boolean; abActiveB: boolean; squelchB: number; abOtherValid: boolean;
  abOtherFreq: number; abOtherMode: string; abOtherLo: number; abOtherHi: number;
  appActive: boolean; hwNrLevel: number; hwNrAuto: boolean; serverNrOn: boolean; hwClientNr: boolean; nrRouteClient: boolean;
  noBar: boolean; chanFreq: number; chanMode: string; chanLo: number; chanHi: number; sinkId: number;
}
const baseCfg = (): Cfg => ({
  isLocal: false, isKiwi: false, isOwrx: false, icom: false, signalMode: 'snr', visualGain: 0,
  hwSquelch: -999, kiwiSq: -130, owrxSq: -150, snrSq: -999, sqlDragging: false, sqlAuto: false, sqlBAuto: false, autoMargin: 6,
  abOn: false, abActiveB: false, squelchB: -999, abOtherValid: false, abOtherFreq: 0, abOtherMode: '', abOtherLo: 0, abOtherHi: 0,
  appActive: true, hwNrLevel: 0, hwNrAuto: false, serverNrOn: false, hwClientNr: false, nrRouteClient: false, noBar: false,
  chanFreq: 7074000, chanMode: 'usb', chanLo: 100, chanHi: 2800, sinkId: -1,
});

// ── one screen's whole JS state (a fresh mount per scenario) ──
class Screen {
  cfg = baseCfg();
  // VibeServerWsClient fields
  sigChanDb = NaN; sigAt = 0; sigCalDb = 0; sigOvlDbfs = NaN; sigAdcOvlAt = 0; sigFloorDb = NaN; sigSnrDb = NaN; sigSnrPkDb = NaN;
  sigNrLive = NaN; sigChanADb = NaN; sigChanBDb = NaN; sigVfoAt = 0; vfoBWatchLvl = NaN; clientLive = NaN; clientAt = 0;
  // SDRScreen refs
  audioSnr: number | null = null; audioDbfs: number | null = null; owrxSmeter: number | null = null; icomDbm: number | null = null;
  floorEma = -1000; meterSmooth = { level: 0, peak: 0, hold: 0 }; abRowSmooth = { a: 0, b: 0 }; sqlAutoOk = false;
  // the bus (ControlsBar createMeterBus L334) + the scaled bus + the mode box
  bus: Record<string, unknown> = { level: 0, peak: 0, snr: 0, dbfs: -120, active: false, link: 0, sql: -1, kbps: 0, fps: 0, agcText: '' };
  everEmitted = false; everAb = false; abOnBus = false;
  scaled = makeScaledMeterState(); sc: Record<string, number> = {}; reading = ''; readLast = 0; text = '';
  readingOver = false; readingSql = false;
  // NR badge (L2655)
  nrShown = -1; nrPend = -1; nrPendAt = 0; hwNrLive = -1;
  // the stand-in auto squelch (both sides run it): an EMA of the channel figure + the margin
  trkBase = NaN; bBase = NaN; bShown = NaN;
  // last refs
  cal = 0; sqlN = -1; emitted = false;

  setCfg(c: Partial<Cfg>) {
    const was = this.cfg;
    this.cfg = { ...this.cfg, ...c };
    if (was.hwNrAuto !== this.cfg.hwNrAuto || was.hwNrLevel !== this.cfg.hwNrLevel || was.hwClientNr !== this.cfg.hwClientNr) {
      this.nrShown = -1; this.nrPend = -1; this.nrPendAt = 0;
      if (!this.cfg.hwNrAuto || this.cfg.hwNrLevel <= 0) this.hwNrLive = -1;   // L2655 setHwNrLive(-1)
    }
    line({ t: 'cfg', ...this.cfg });
  }

  // VibeServerWsClient._handleSpectrumMessage, the `sig` branch (L2944–2967)
  onSig(msg: Record<string, unknown>, now: number, text: string) {
    line({ t: 'sig', at: now, text });
    const abActive = this.cfg.abOn && this.cfg.abActiveB ? 'B' : 'A';
    const c = Number(msg.chan);
    this.sigCalDb = typeof msg.cal === 'number' && Number.isFinite(msg.cal) ? msg.cal : 0;
    this.sigOvlDbfs = typeof msg.ovlDbfs === 'number' && Number.isFinite(msg.ovlDbfs) ? msg.ovlDbfs : NaN;
    if (msg.adcOvl === 1 || msg.adcOvl === true) this.sigAdcOvlAt = now;
    { const f = Number(msg.floor); if (Number.isFinite(f) && f > -500) this.sigFloorDb = f; }
    this.sigSnrDb = abActive !== 'B' && typeof msg.snr === 'number' && Number.isFinite(msg.snr) ? msg.snr : NaN;
    this.sigSnrPkDb = abActive !== 'B' && typeof msg.snrPk === 'number' && Number.isFinite(msg.snrPk) ? msg.snrPk : NaN;
    this.sigNrLive = typeof msg.nrLive === 'number' && Number.isFinite(msg.nrLive) ? msg.nrLive : NaN;
    const cb = typeof msg.chanB === 'number' && Number.isFinite(msg.chanB) ? msg.chanB : NaN;
    if (Number.isFinite(c) && c > -500) { this.sigChanADb = c; this.sigChanBDb = cb; this.sigVfoAt = now; }
    if (abActive === 'B') {
      if (Number.isFinite(cb)) { this.sigChanDb = cb; this.sigAt = now; }
      return;
    }
    if (Number.isFinite(c) && c > -500) { this.sigChanDb = c; this.sigAt = now; }
  }
  ext(kind: string, a: number, b: number, now: number) {
    line({ t: 'ext', kind, a, b, at: now });
    if (kind === 'uber') { this.audioSnr = a; if (Number.isFinite(b)) this.audioDbfs = b; }   // L8969–8973
    else if (kind === 'smeter') this.owrxSmeter = a;                                         // L10168
    else if (kind === 'icom') this.icomDbm = Number.isFinite(a) ? a : null;                  // L10120
    else if (kind === 'meterDb') { this.sigChanDb = a; this.sigAt = now; }                   // WsClient L1139 / L1180
    else if (kind === 'vfoBLvl') this.vfoBWatchLvl = a;
    else if (kind === 'clientNr') { this.clientLive = a; if (Number.isFinite(a)) this.clientAt = now; }   // setClientNrState
    else if (kind === 'busEmit') { if (this.everEmitted) this.busEmit(now); }               // another emit on the bus
  }
  // VibeServerAdapter readers (L243–282) + VibeServerWsClient.channelLevelVfoDb (L1101–1107), at `now`
  channelLevelDb(now: number) { return Number.isFinite(this.sigChanDb) && now - this.sigAt <= 1000 ? this.sigChanDb : NaN; }
  channelSnrDb(now: number) { return Number.isFinite(this.sigSnrDb) && now - this.sigAt <= 1000 ? this.sigSnrDb : NaN; }
  displaySnrDb(now: number) { return Number.isFinite(this.sigSnrPkDb) && now - this.sigAt <= 1000 ? this.sigSnrPkDb : NaN; }
  channelFloorDb(now: number) { return Number.isFinite(this.sigFloorDb) && now - this.sigAt <= 1000 ? this.sigFloorDb : NaN; }
  meterCalDb() { return this.sigCalDb || 0; }
  channelLevelVfoDb(v: 'A' | 'B', now: number) {
    const fresh = now - this.sigVfoAt <= 1000;
    if (v === 'A') return fresh && Number.isFinite(this.sigChanADb) ? this.sigChanADb : NaN;
    if (fresh && Number.isFinite(this.sigChanBDb)) return this.sigChanBDb;
    return Number.isFinite(this.vfoBWatchLvl) && this.vfoBWatchLvl > -150 ? this.vfoBWatchLvl : NaN;
  }
  nrLive(now: number) {   // VibeServerAdapter.nrLive (L245–251)
    const srv = Number.isFinite(this.sigNrLive) && now - this.sigAt <= 1500 ? this.sigNrLive : NaN;
    return nrLiveShown(this.cfg.nrRouteClient ? 'client' : 'server', { live: this.clientLive, at: this.clientAt }, srv, now, 1500);
  }
  // L2654–2667 per frame (see the header)
  nrTick(now: number) {
    const C = this.cfg;
    if (!C.hwNrAuto || C.hwNrLevel <= 0) { this.hwNrLive = -1; this.nrShown = -1; this.nrPend = -1; return; }
    const live = C.hwClientNr ? this.nrLive(now) : NaN;
    if (!Number.isFinite(live)) { if (this.nrShown !== -1) { this.nrShown = -1; this.hwNrLive = -1; } return; }
    const pct = Math.round(Math.min(nrLevelOfReport(true, live), C.hwNrLevel) * 5);
    if (this.nrShown < 0 || Math.abs(pct - this.nrShown) >= 5) { this.nrShown = pct; this.nrPend = -1; this.hwNrLive = pct; return; }
    if (pct === this.nrShown) { this.nrPend = -1; return; }
    if (pct !== this.nrPend) { this.nrPend = pct; this.nrPendAt = now; return; }
    if (now - this.nrPendAt >= 1000) { this.nrShown = pct; this.nrPend = -1; this.hwNrLive = pct; }
  }
  // one emit as the bus's subscribers see it: useScaledMeterBus + useModeReading
  busEmit(now: number) {
    const unit = this.cfg.signalMode as MeterUnit;
    const m = this.bus as { level: number; peak: number; snr: number; dbfs: number; sql?: number; sqlVal?: number; gate?: boolean; adcOvl?: boolean };
    const sv = scaleMeterValues(m, unit, this.scaled);
    this.sc = { sLevel: sv.level, sRaw: sv.raw as number, sPeak: sv.peak, sSql: sv.sql as number };
    this.text = formatReading(unit, meterReading(unit, m));   // ControlsBar meterText (L397)
    if (this.text !== this.reading && now - this.readLast >= 100) { this.reading = this.text; this.readLast = now; }
    const ovl = this.cfg.noBar && !!m.adcOvl;
    this.readingOver = ovl;
    this.readingSql = sqlClosedOf(m.sql ?? -1, m.gate, m.level) && !ovl;
  }

  /** SDRScreen onSpectrum — the meter block. `s` = the status this frame carries. */
  frame(newBins: Float32Array, s: { centerHz: number; bwHz: number; binCount: number; trueCenterHz?: number; trueBwHz?: number }, now: number) {
    const C = this.cfg;
    line({ t: 'frame', now, bins: newBins.length ? Array.from(newBins) : null, binCount: s.binCount, centerHz: s.centerHz, bwHz: s.bwHz,
           trueCenterHz: s.trueCenterHz ?? null, trueBwHz: s.trueBwHz ?? null });
    const isLocal = C.isLocal, isKiwi = C.isKiwi, isOwrx = C.isOwrx;
    const sf0 = { frequency: C.chanFreq, mode: C.chanMode, bandwidthLow: C.chanLo, bandwidthHigh: C.chanHi };
    this.nrTick(now);
    this.emitted = false;
    // L10724–10731
    const sigOk = isLocal && Number.isFinite(this.channelLevelDb(now)) && Number.isFinite(this.channelSnrDb(now));
    const hasBins = newBins.length > 0;
    if (hasBins || (sigOk && s.binCount > 0)) {   // L10790
      const len = newBins.length;
      // L10793–10799
      const bwFrac = Math.min(1, (sf0.bandwidthHigh - sf0.bandwidthLow) / Math.max(1, s.bwHz));
      const half = Math.floor((bwFrac * len) / 2);
      const mid = Math.floor(len / 2);
      let peak = -200;
      for (let i = Math.max(0, mid - half); i <= Math.min(len - 1, mid + half); i++) {
        if (newBins[i] > peak) peak = newBins[i];
      }
      // L10804–10806
      let snrDb = this.audioSnr != null
        ? this.audioSnr - 10 * Math.log10(Math.max(100, Math.abs(sf0.bandwidthHigh - sf0.bandwidthLow)))
        : 0;
      // L10819–10833
      if (isLocal) {
        const sc = this.channelLevelDb(now), sf = this.channelFloorDb(now), ss = this.channelSnrDb(now);
        if (Number.isFinite(ss)) snrDb = ss;
        else if (Number.isFinite(sc) && Number.isFinite(sf)) snrDb = Math.max(0, sc - sf);
        else {
          let sum = 0;
          for (let i = 0; i < len; i++) sum += newBins[i];
          const floor = sum / len;
          snrDb = Math.max(0, peak - floor);
        }
      }
      // L10840–10844
      let snrShowDb = snrDb, snrIsPk = false;
      if (isLocal) {
        const pk = this.displaySnrDb(now);
        if (Number.isFinite(pk)) { snrShowDb = pk; snrIsPk = true; }
      }
      // L10849
      const owrxDbm = this.owrxSmeter ?? (C.icom ? this.icomDbm : null);
      // L10860–10864
      const vsChan = isLocal ? this.channelLevelDb(now) : NaN;
      const chDbfs = (owrxDbm == null && !isKiwi && !isLocal && this.audioDbfs != null)
        ? this.audioDbfs
        : Number.isFinite(vsChan) ? vsChan : peak;
      // L10872–10875
      const calDb = isLocal ? this.meterCalDb() : 0;
      this.cal = calDb;
      const vg = C.visualGain + calDb;
      const levelDbm = (owrxDbm ?? chDbfs) + vg;
      // L10879–10884
      const abRows = isLocal && C.abOn;
      const chA0 = abRows ? this.channelLevelVfoDb('A', now) : NaN;
      const chA = Number.isFinite(chA0) ? chA0 : chDbfs;
      const chB = abRows ? this.channelLevelVfoDb('B', now) : NaN;
      // L10891–10893
      const meterBk: MeterBackend = meterBackendOf({ isLocal, isKiwi, isOwrx, icom: C.icom });
      const sqlGate = sqlGateOf(meterBk);
      const barMap: SigBarMap = barMapFor(meterBk, C.signalMode, snrIsPk);
      const levelRaw = owrxDbm ?? chDbfs;
      // L10895–10900
      if (backendHasSnr(meterBk) && !C.sqlDragging && Number.isFinite(levelRaw) && Number.isFinite(snrShowDb)) {
        const floorInst = levelRaw - snrShowDb;
        const f = this.floorEma;
        this.floorEma = f <= -900 ? floorInst : f + 0.1 * (floorInst - f);
      }
      const frame: MeterFrame = { map: barMap, vg, floor: this.floorEma };
      const norm = levelPos(frame, levelRaw, snrShowDb);
      // L10905–10907
      const sm = this.meterSmooth;
      sm.level += (norm > sm.level ? 0.85 : 0.35) * (norm - sm.level);
      peakStep(sm, sm.level);
      // L10931–10932 (sqlThrOf L6399)
      const sqlThrOf = (b: MeterBackend): number =>
        b === 'vibe' ? C.hwSquelch : b === 'kiwi' ? C.kiwiSq : b === 'owrx' ? C.owrxSq : b === 'ubersdr' ? C.snrSq : NaN;
      let sqlThr = sqlIsOn(meterBk, sqlThrOf(meterBk)) ? sqlThrOf(meterBk) : NaN;
      let sqlN = Number.isFinite(sqlThr) ? sqlPos(sqlGate, frame, sqlThr) : -1;
      // L10943–10948
      const rawLevelDbm = levelDbm - vg;
      const gate = meterBk === 'kiwi' ? sqlClosed('kiwi', C.kiwiSq, rawLevelDbm)
        : meterBk === 'vibe'           ? sqlClosed('vibe', C.hwSquelch, chA)
        : meterBk === 'ubersdr'        ? sqlClosed('ubersdr', C.snrSq, snrDb)
        : meterBk === 'icom'           ? false
        : undefined;
      // L10964–10969
      const autoChan = meterBk === 'kiwi' ? rawLevelDbm
        : meterBk === 'vibe'            ? chA
        : meterBk === 'ubersdr'         ? snrDb
        : NaN;
      const autoOk = Number.isFinite(autoChan);
      this.sqlAutoOk = autoOk;
      if (C.sqlAuto && autoOk) {
        // ── the stand-in tracker (the real one is ported separately); the hook returns `decide` (L11044–11045) ──
        this.trkBase = Number.isFinite(this.trkBase) ? this.trkBase + (autoChan - this.trkBase) * 0.05 : autoChan;
        const decide = this.trkBase + C.autoMargin;
        sqlThr = decide;
        sqlN = sqlPos(sqlGate, frame, decide);
      }
      // L11065
      const sqlVal = sqlN >= 0 ? sqlReadout(sqlGate, frame, C.signalMode === 'snr', sqlThr) : NaN;
      this.sqlN = sqlN;
      // L11115–11150
      let abEmit: Record<string, number | boolean> | undefined;
      let mSql = sqlN, mSqlVal = sqlVal, mGate = gate;
      if (abRows) {
        const bSl = C.abActiveB ? sf0 : (C.abOtherValid ? {} : null);
        if (C.sqlBAuto && Number.isFinite(chB) && bSl) {
          // stand-in sqlBTrack.tick: shown = EMA(chB) + margin
          this.bBase = Number.isFinite(this.bBase) ? this.bBase + (chB - this.bBase) * 0.05 : chB;
          this.bShown = this.bBase + C.autoMargin;
          void S_BAR_TOP_DB;
        }
        const sqB = C.squelchB;
        const rowFrame: MeterFrame = { map: 'level', vg, floor: NaN };
        const bPos = (db: number) => barPos('level', db + vg);
        const nB = Number.isFinite(chB) ? bPos(chB) : 0;
        const nA = bPos(chA);
        const sab = this.abRowSmooth;
        sab.a += (nA > sab.a ? 0.85 : 0.35) * (nA - sab.a);
        sab.b += (nB > sab.b ? 0.85 : 0.35) * (nB - sab.b);
        const bThr = C.sqlBAuto && Number.isFinite(this.bShown) ? this.bShown
          : vsSqlOn(sqB) ? sqB : NaN;
        const bSqlN = Number.isFinite(bThr) ? sqlPos('level', rowFrame, bThr) : -1;
        const aSqlRow = Number.isFinite(sqlThr) ? sqlPos('level', rowFrame, sqlThr) : -1;
        const bGate = sqlClosed('vibe', sqB, chB);
        abEmit = { aLevel: sab.a, aRaw: nA, aSql: aSqlRow, aGate: !!gate, bLevel: sab.b, bRaw: nB, bSql: bSqlN, bGate };
        if (C.abActiveB) {
          mSql = Number.isFinite(bThr) ? sqlPos('level', frame, bThr) : -1; mGate = bGate;
          mSqlVal = mSql < 0 ? NaN : sqlReadout('level', frame, C.signalMode === 'snr', bThr);
        }
      }
      // L11155–11163
      let barOvl: { ovlEdge?: number; adcOvl?: boolean } = {};
      if (isLocal && owrxDbm == null) {
        const ovlRaw = this.sigOvlDbfs;
        const at = this.sigAdcOvlAt;
        barOvl = {
          ovlEdge: C.signalMode === 'snr' ? (snrIsPk ? undefined : snrOvlEdge(ovlRaw, vsChan, snrDb)) : ovlEdgeDb(ovlRaw, vg),
          adcOvl: at > 0 && now - at < SIG_BAR_ADC_OVL_HOLD_MS,
        };
      }
      if (C.appActive) {
        // L11166–11177 (pacedSignalEmit → straight to the bus: see the header)
        const v = {
          level: sm.level, peak: sm.peak, snr: snrShowDb, dbfs: levelDbm, raw: norm, barMap, ...barOvl,
          active: owrxDbm != null ? owrxDbm > -110 : snrDb > 6,
          sql: mSql, sqlVal: mSqlVal, gate: mGate,
          ...(abEmit ? { ab: abEmit } : {}),
        };
        this.bus = { ...this.bus, ...v, link: this.bus.link };
        this.everEmitted = true; this.abOnBus = !!abEmit; if (abEmit) this.everAb = true;
        this.emitted = true;
        this.busEmit(now);
      }
      line({ t: 'dbg', snrDb, snrShowDb, norm, levelDbm });
    }
    this.writeOut();
  }
  writeOut() {
    const b = this.bus as Record<string, unknown>;
    const ab = (b.ab ?? {}) as Record<string, unknown>;
    const gate = b.gate === undefined ? -1 : b.gate ? 1 : 0;
    const mapN = { level: 0, snr: 1, snrpk: 2, dbf: 3 } as Record<string, number>;
    line({
      t: 'out', emitted: this.emitted, ever: this.everEmitted, everAb: this.everAb,
      level: b.level, peak: b.peak, snr: b.snr, dbfs: b.dbfs, raw: b.raw ?? 0, active: b.active,
      barMap: mapN[(b.barMap as string) ?? 'level'] ?? 0, sql: b.sql, sqlVal: b.sqlVal ?? NaN, gate,
      ovlEdge: b.ovlEdge ?? NaN, adcOvl: !!b.adcOvl, abOn: this.abOnBus,
      aLevel: ab.aLevel ?? 0, aRaw: ab.aRaw ?? 0, aSql: ab.aSql ?? -1, aGate: !!ab.aGate,
      bLevel: ab.bLevel ?? 0, bRaw: ab.bRaw ?? 0, bSql: ab.bSql ?? -1, bGate: !!ab.bGate,
      ...this.sc, text: this.text, reading: this.reading, readingOver: this.readingOver, readingSql: this.readingSql,
      nrBadge: nrBadgeText({ serverNr: this.cfg.serverNrOn, level: this.cfg.hwNrLevel, adaptive: this.cfg.hwNrAuto, live: this.hwNrLive }),
      nrLive: this.hwNrLive, sqlAutoOk: this.sqlAutoOk, cal: this.cal, floorEma: this.floorEma, sqlN: this.sqlN,
    });
  }
}

// ── scenarios ─────────────────────────────────────────────────────────────────────────────────────────────────────────
const N = 128;
function makeBins(floorDb: number, sigDb: number | null, widthBins: number, offset = 0): Float32Array {
  const b = new Float32Array(N);
  for (let i = 0; i < N; i++) b[i] = floorDb + 2.5 * gauss();
  if (sigDb != null) for (let k = -widthBins; k <= widthBins; k++) {
    const i = N / 2 + offset + k; if (i >= 0 && i < N) b[i] = Math.max(b[i], sigDb - Math.abs(k) * 3 + gauss());
  }
  return b;
}
type Env = (t: number) => number | null;   // signal level over the floor, dB (null = no signal)
const steady: Env = () => 40;
const fading: Env = (t) => { const e = 18 + 14 * Math.sin(t / 900) + 8 * Math.sin(t / 137) + 4 * gauss(); return e < 3 ? null : e; };
const noise: Env = () => null;
const bursty: Env = (t) => ((t / 1000) % 7 < 3 ? 30 + 6 * gauss() : null);

interface Plan {
  name: string; cfg: Partial<Cfg>; frames: number; env: Env;
  floor: number;               // the band's floor (dBFS / dBm)
  sig?: boolean;               // a VibeServer sending `sig`
  sigPk?: boolean; sigSnr?: boolean; sigCal?: number; sigOvl?: boolean; sigNr?: boolean; sigB?: boolean;
  uber?: boolean; smeter?: boolean; icom?: boolean;
  light?: boolean;             // frames arrive without bins while `sig` is live (setWantBins(false))
  script?: (sc: Screen, i: number, now: number) => void;   // config changes over time
}
const modes: Array<'snr' | 'smeter' | 'dbfs'> = ['snr', 'smeter', 'dbfs'];
const plans: Plan[] = [
  { name: 'vibe steady', cfg: { isLocal: true, hwClientNr: true }, frames: 1500, env: steady, floor: -100, sig: true, sigSnr: true, sigCal: 3.5,
    script: (sc, i) => { if (i % 300 === 0) sc.setCfg({ signalMode: modes[(i / 300) % 3] }); if (i === 600) sc.setCfg({ hwSquelch: -80 }); if (i === 900) sc.setCfg({ hwSquelch: -999 }); } },
  { name: 'vibe fading + snrPk + squelch + drag + trim', cfg: { isLocal: true, hwClientNr: true, hwSquelch: -75, visualGain: 4 }, frames: 2000, env: fading, floor: -98,
    sig: true, sigSnr: true, sigPk: true, sigCal: -2.1, sigOvl: true,
    script: (sc, i) => {
      if (i % 250 === 0) sc.setCfg({ signalMode: modes[(i / 250) % 3] });
      if (i === 400) sc.setCfg({ sqlDragging: true }); if (i === 460) sc.setCfg({ sqlDragging: false, hwSquelch: -82 });
      if (i === 700) sc.setCfg({ visualGain: -6 }); if (i === 1200) sc.setCfg({ noBar: true });
      if (i === 1500) sc.setCfg({ appActive: false }); if (i === 1580) sc.setCfg({ appActive: true });
    } },
  { name: 'vibe noise only, older server (no snr: chan − floor), then no sig at all (frame mean)', cfg: { isLocal: true }, frames: 1200, env: noise, floor: -110, sig: true,
    script: (sc, i) => { if (i % 200 === 0) sc.setCfg({ signalMode: modes[(i / 200) % 3] }); } },
  { name: 'vibe overload spikes + NR live swings', cfg: { isLocal: true, hwClientNr: true, hwNrLevel: 15, hwNrAuto: true, signalMode: 'smeter' }, frames: 2000, env: bursty, floor: -60,
    sig: true, sigSnr: true, sigOvl: true, sigNr: true, sigCal: 0,
    script: (sc, i) => {
      if (i === 500) sc.setCfg({ signalMode: 'snr' }); if (i === 900) sc.setCfg({ hwNrLevel: 8 }); if (i === 1100) sc.setCfg({ nrRouteClient: true });
      if (i === 1400) sc.setCfg({ hwNrAuto: false }); if (i === 1500) sc.setCfg({ hwNrAuto: true, signalMode: 'dbfs' }); if (i === 1700) sc.setCfg({ serverNrOn: true });
    } },
  { name: 'vibe A/B + auto squelch (A and B) + light frames', cfg: { isLocal: true, hwClientNr: true, hwSquelch: -90 }, frames: 2000, env: fading, floor: -95,
    sig: true, sigSnr: true, sigPk: true, sigB: true, light: true,
    script: (sc, i) => {
      if (i === 100) sc.setCfg({ abOn: true, squelchB: -85, abOtherValid: true, abOtherFreq: 7080000, abOtherMode: 'lsb', abOtherLo: -2800, abOtherHi: -100 });
      if (i === 400) sc.setCfg({ abActiveB: true }); if (i === 700) sc.setCfg({ sqlAuto: true });
      if (i === 900) sc.setCfg({ sqlBAuto: true }); if (i === 1100) sc.setCfg({ abActiveB: false, signalMode: 'smeter' });
      if (i === 1300) sc.setCfg({ signalMode: 'snr' }); if (i === 1500) sc.setCfg({ abOn: false }); if (i === 1700) sc.setCfg({ sqlAuto: false });
    } },
  { name: 'ubersdr audio snr/dbfs + snr squelch + auto', cfg: {}, frames: 1500, env: fading, floor: -105, uber: true,
    script: (sc, i) => {
      if (i % 300 === 0) sc.setCfg({ signalMode: modes[(i / 300) % 3] }); if (i === 200) sc.setCfg({ snrSq: 10 }); if (i === 500) sc.setCfg({ sqlDragging: true });
      if (i === 560) sc.setCfg({ sqlDragging: false, snrSq: 14 }); if (i === 800) sc.setCfg({ sqlAuto: true }); if (i === 1100) sc.setCfg({ sqlAuto: false, snrSq: -999, serverNrOn: true, hwNrLevel: 10 });
      if (i === 1200) sc.setCfg({ chanLo: -5000, chanHi: 5000, chanMode: 'am' });
    } },
  { name: 'kiwi S-meter + kiwi squelch + auto', cfg: { isKiwi: true, signalMode: 'smeter' }, frames: 1500, env: fading, floor: -120, smeter: true,
    script: (sc, i) => { if (i === 300) sc.setCfg({ kiwiSq: -100 }); if (i === 600) sc.setCfg({ sqlAuto: true }); if (i === 900) sc.setCfg({ sqlAuto: false, signalMode: 'dbfs' });
      if (i === 1000) sc.setCfg({ visualGain: 10 }); if (i === 1200) sc.setCfg({ kiwiSq: -130 }); } },
  { name: 'owrx S-meter + owrx squelch (gate unknown)', cfg: { isOwrx: true, signalMode: 'smeter' }, frames: 1200, env: bursty, floor: -115, smeter: true,
    script: (sc, i) => { if (i === 200) sc.setCfg({ owrxSq: -95 }); if (i === 600) sc.setCfg({ signalMode: 'dbfs', owrxSq: -150 }); if (i === 900) sc.setCfg({ owrxSq: -105, sqlAuto: true }); } },
  { name: 'icom (radio S-meter; null at times)', cfg: { icom: true, signalMode: 'smeter' }, frames: 1000, env: steady, floor: -100, icom: true,
    script: (sc, i) => { if (i === 500) sc.setCfg({ signalMode: 'snr' }); } },
];

for (const p of plans) {
  const sc = new Screen();
  seed = (seed ^ p.name.length * 7919) | 0;
  line({ t: 'scenario', name: p.name });
  sc.setCfg({ ...baseCfg(), ...p.cfg });
  let now = 1_734_000_000_000 + Math.floor(rnd() * 1000);
  let sigGapUntil = 0;
  for (let i = 0; i < p.frames; i++) {
    p.script?.(sc, i, now);
    now += 50 + Math.round(gauss() * 8);            // ~20 fps with jitter
    if (rnd() < 0.02) now += 400 + Math.round(rnd() * 900);   // a stall (staleness rules engage past 1 s)
    const lvl = p.env(now);
    const chanLvl = lvl == null ? p.floor + 3 * gauss() : p.floor + lvl + 2 * gauss();
    // `sig`, at the engine rate (sometimes twice per frame, sometimes missing — and an old server sends no snr)
    if (p.sig && now > sigGapUntil) {
      if (rnd() < 0.003) sigGapUntil = now + 1500 + rnd() * 1500;   // the server's `sig` stops for a while
      const n = rnd() < 0.15 ? 2 : rnd() < 0.08 ? 0 : 1;
      for (let k = 0; k < n; k++) {
        const msg: Record<string, unknown> = { type: 'sig', chan: r1(chanLvl + gauss()), floor: r1(p.floor + gauss() * 0.3) };
        if (p.sigB && sc.cfg.abOn) msg.chanB = r1(p.floor + 10 + 8 * Math.sin(now / 700) + gauss());
        if (p.sigCal != null) msg.cal = p.sigCal;
        if (p.sigOvl) msg.ovlDbfs = -20;
        if (p.sigOvl && rnd() < 0.01) msg.adcOvl = 1;
        if (p.sigSnr && !(p.name.includes('older') && i > 300)) msg.snr = r1(Math.max(0, chanLvl - p.floor - 3));
        if (p.sigPk) msg.snrPk = r1(Math.max(0, chanLvl - p.floor + 8 + gauss()));
        if (p.sigNr && rnd() < 0.9) msg.nrLive = Math.round((0.3 + 0.6 * (0.5 + 0.5 * Math.sin(now / 3000)) + 0.05 * gauss()) * 1000) / 1000;
        const text = JSON.stringify(msg);
        if (!(p.name.includes('older') && i > 700)) sc.onSig(JSON.parse(text), now - 5 + k, text);
      }
    }
    if (p.uber && rnd() < 0.9) sc.ext('uber', r1(chanLvl - p.floor + 30 + 34), rnd() < 0.1 ? NaN : r1(chanLvl), now - 3);
    if (p.smeter && rnd() < 0.5) sc.ext('smeter', r1(chanLvl), 0, now - 7);
    if (p.icom && rnd() < 0.3) sc.ext('icom', rnd() < 0.1 ? NaN : r1(chanLvl), 0, now - 9);
    if (p.sigNr && sc.cfg.nrRouteClient && rnd() < 0.5) sc.ext('clientNr', rnd() < 0.2 ? NaN : Math.round(rnd() * 1.4 * 1000) / 1000, 0, now - 2);
    if (p.sigB && sc.cfg.abOn && rnd() < 0.1) sc.ext('vfoBLvl', r1(p.floor + 12 + gauss()), 0, now - 4);
    if (rnd() < 0.03) sc.ext('busEmit', 0, 0, now - 1);
    // the frame: geometry + bins (light while `sig` is live, when asked)
    const bwHz = 192000, binCount = N;
    const light = !!p.light && i % 3 !== 0;
    const bins = light ? new Float32Array(0) : makeBins(p.floor - 8, lvl == null ? null : p.floor - 8 + lvl, 2, (i % 50 === 0) ? 3 : 0);
    sc.frame(bins, { centerHz: sc.cfg.chanFreq, bwHz, binCount, trueCenterHz: sc.cfg.chanFreq + (i % 2 ? 0 : 1), trueBwHz: bwHz }, now);
  }
}
out.end();
out.on('finish', () => console.log(`parity_meter_dump: ${plans.length} scenarios → ${outPath}`));
