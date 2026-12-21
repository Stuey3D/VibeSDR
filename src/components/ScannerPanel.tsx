/**
 * ★★ V12 THE SCANNER — the body of the DECODER BOX when SCANNER is the decoder (docs/v12/SCANNER.md). Stuart, 2026-10-27:
 *    "scanner is going to be another decoder box item." So it lives in DecoderPanel's box — same open / minimise / BIG,
 *    same pad and keyboard rules (the box's list zone walks the items below, Enter presses) — and the header carries the
 *    title SCANNER and the three source keys BAND · BOOKMARKS · MANUAL (DecoderPanel draws those). This is the body:
 *
 *    status   ● STOPPED  128.590 MHz – London South Information · S5 auto
 *    live     START/STOP · HOLD · SKIP · IGNORE   (+ TAG in MANUAL)       ← exactly three live controls, plus start
 *    stay     DELAY 2 s · MAX HOLD OFF                                     ← how long a stop lasts (Stuart 12-20)
 *    source   BAND: Lo / Hi / step / mode (+ a band list that fills them) · BOOKMARKS: the groups · MANUAL: the tags
 *    found    128.590 MHz – London South Information      [IGNORE]       ← Ignore is THE row action; tune / → tag /
 *             (Ignore? on a repeat offender)                                → bookmark are secondary (tap the row)
 *    settings threshold AUTO / manual · ☐ Record on stop
 *    presets  SAVE AS SCAN… · the saved ones · the bundled starters (CLONE)
 *
 * ★★ VOICEOVER FROM DAY ONE (brief §7.5): every key has a label and a hint, the steppers are `adjustable` (swipe up /
 *    down), each row reads as a sentence, and the engine announces every state change (useScanner → AccessibilityInfo).
 * ★ The decoder font throughout (DecoderShell) — the display font is for the main controls only.
 * ★ Pure logic lives in services/scanner.ts; this file only draws it.
 */
import React, { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { ScrollView, StyleSheet, Text, TextInput, TouchableOpacity, View } from 'react-native';
import { DECODER_FONT, useDecoderStyles, useDecoderTokens, type DecoderTokens, type PanelSlot } from './DecoderShell';
import { scrollLane } from '../constants/popupTokens';
import { formatReading } from '../constants/meters';
import { usePadField } from './ControllerKeyboard';
import {
  type ScannerController, FINE_STEPS, type BandChoice, type ScanPreset, type FoundSignal, type MeterMode, type ScanTag,
  freqText, modeText, nameTolerance, sMeterDetents, snapSMeter, setTrigger, HANG_MIN_MS, HANG_MAX_MS, LIMIT_MIN_MS,
  LIMIT_MAX_MS, defaultTagLabel, scanRowText, type RangeUnit,
} from '../services/scanner';
import type { SDRMode } from '../services/sdrProtocol';

/** MAX HOLD's steps — a scanner's, not a slider's: short for a busy band, long for a net. */
const MAX_HOLD_STEPS = [5_000, 10_000, 15_000, 20_000, 30_000, 45_000, 60_000, 90_000, 120_000, 180_000, 300_000, 600_000]
  .filter((v) => v >= LIMIT_MIN_MS && v <= LIMIT_MAX_MS);
const holdText = (ms: number) => (ms < 60_000 ? `${Math.round(ms / 1000)} s` : ms % 60_000 ? `${(ms / 60_000).toFixed(1)} min` : `${ms / 60_000} min`);

export interface ScannerNav { len: number; press: (i: number) => void }

export interface ScannerPanelProps {
  ctl: ScannerController;
  /** ★★★ 12-21 the audio box's AUTO SQUELCH, shared (one state): on, it drives the stops (scanner.ts ScanSample.sqOpen). */
  sqlAuto?: boolean;
  /** This receiver gives the channel reading auto squelch needs. */
  sqlAutoOk?: boolean;
  onSqlAuto?: (on: boolean) => void;
  /** ABOVE NOISE, 4–20 dB — the same slider as the audio box's. */
  sqlMargin?: number;
  onSqlMargin?: (db: number) => void;
  /** Bumped by the hook on every engine change — the panel re-reads `ctl`. */
  rev: number;
  meterMode: MeterMode;
  bands: BandChoice[];
  bookmarkGroups: string[];
  bookmarkGroup: string;
  onBookmarkGroup: (g: string) => void;
  presets: ScanPreset[];
  onLoadPreset: (p: ScanPreset) => void;
  onSavePreset: (name: string) => void;
  onDeletePreset: (id: string) => void;
  onClonePreset: (p: ScanPreset) => void;
  /** Snapshot the current VFO into a tag (frequency, mode, passband, noise floor). */
  onTagHere: () => void;
  onTune: (hz: number, mode: SDRMode) => void;
  onBookmark: (hz: number, mode: SDRMode, name?: string) => void;
  onTagFound: (f: FoundSignal) => void;
  nameFor: (hz: number, tolHz: number) => string | undefined;
  /** The audio engine can record here (record-on-stop is offered only then). */
  canRecord: boolean;
  /** ★★★ b101 the server runs the HF voice skimmer (its list arrives): the VOICE ONLY tick is offered only then. */
  voiceSkim?: boolean;
  bodyStyle?: object;
  /** The decoder box's list focus (-1 = none) and the nav it walks. */
  focusIdx: number;
  navRef: React.MutableRefObject<ScannerNav>;
  /** ★★ beta96 iPhone Duo half-open BIG (decoderShellLayout LIST_DECODER_SPLIT): the status and the live keys stay here
   *  (the upper panel, `bodyStyle`), and the source, FOUND, settings and saved scans go to the lower panel through
   *  `slot`, at `lowerStyle` — each panel its own scroll. One instance, so the two halves share their state; the pad's
   *  list walks both in the same order as the one box. Absent = the one box, as always. */
  split?: { slot: PanelSlot; lowerStyle: object };
}

const MODES: SDRMode[] = ['am', 'nfm', 'usb', 'lsb', 'cwu', 'wfm'];
const STEPS = [500, 1000, 2500, 5000, 6250, 8333, 9000, 10000, 12500, 25000, 100000];


function stateWord(s: string): string {
  return s === 'SETTLING' || s === 'SAMPLING' ? 'SCANNING' : s;   // ★★★ b101 'WATCHING' says itself
}

export default function ScannerPanel(p: ScannerPanelProps) {
  const s = useDecoderStyles(makeStyles);
  const tk = useDecoderTokens();
  const c = p.ctl;
  const [showSettings, setShowSettings] = useState(false);
  const [showBands, setShowBands] = useState(false);
  /** ★ 12-21 the panel's own scroller and where the band section sits in it — the band list scrolls itself into view. */
  const outerRef = useRef<ScrollView>(null);
  const bandSecY = useRef(0);
  const [openRow, setOpenRow] = useState<number | null>(null);
  const [saving, setSaving] = useState<string | null>(null);
  const [undo, setUndo] = useState<{ text: string; fn: () => void } | null>(null);
  useEffect(() => { if (!undo) return; const t = setTimeout(() => setUndo(null), 6000); return () => clearTimeout(t); }, [undo]);
  // ★ The Lo / Hi fields are text while typed; the engine only ever sees a parsed number.
  const [loTxt, setLoTxt] = useState(''); const [hiTxt, setHiTxt] = useState('');
  // ★ 5 decimals: an 8.33 kHz channel (118.00833) must read back as itself, not as 118.0083.
  const mhzTxt = (hz: number) => (hz > 0 ? (hz / 1e6).toFixed(5).replace(/0+$/, '').replace(/\.$/, '') : '');
  const syncText = () => { setLoTxt(c.band ? mhzTxt(c.band.loHz) : ''); setHiTxt(c.band ? mhzTxt(c.band.hiHz) : ''); };
  useEffect(() => {
    syncText();
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [c.band?.loHz, c.band?.hiHz]);

  /* ★ A PAD: Enter on Lo / Hi / the name opens the controller keyboard (frequency in MHz, text); keyboard or touch: the
   *  cursor goes in the field as always (ControllerKeyboard usePadField). */
  const loRef = useRef<TextInput | null>(null), hiRef = useRef<TextInput | null>(null), nameRef = useRef<TextInput | null>(null);
  const live = useRef({ loTxt, hiTxt, saving }); live.current = { loTxt, hiTxt, saving };
  const loField = usePadField({ ref: loRef, mode: 'frequency', title: 'Scan from (MHz)', unit: () => 'mhz', unitLocked: true,
    getValue: () => live.current.loTxt, setValue: setLoTxt, onSubmit: (v, u) => { applyRange(v, live.current.hiTxt, { lo: u }); } });
  const hiField = usePadField({ ref: hiRef, mode: 'frequency', title: 'Scan to (MHz)', unit: () => 'mhz', unitLocked: true,
    getValue: () => live.current.hiTxt, setValue: setHiTxt, onSubmit: (v, u) => { applyRange(live.current.loTxt, v, { hi: u }); } });
  const nameField = usePadField({ ref: nameRef, mode: 'text', title: 'Name this scan',
    getValue: () => live.current.saving ?? '', setValue: (v) => setSaving(v),
    onSubmit: (v) => { if (!v.trim()) return 'Enter a name.'; p.onSavePreset(v.trim()); setSaving(null); } });

  const running = c.running();
  const cfg = c.config;
  const step = c.band?.stepHz;
  const cur = c.current;
  const curName = cur ? p.nameFor(cur.frequency, nameTolerance(cur, c.source === 'band' ? step : undefined)) : undefined;
  const fam = p.meterMode === 'snr' ? 'snr' : 'dbfs';
  const thr = c.effectiveThreshold();
  const thrText = Number.isFinite(thr) ? formatReading(p.meterMode, thr) : '—';
  const found = c.foundRows();

  // ── The nav list (the decoder box's list zone walks this; Enter presses) ─────────────────────────────────────
  const items: { key: string; press: () => void }[] = [];
  const add = (key: string, press: () => void) => { items.push({ key, press }); return key; };
  const hl = (key: string) => (items[p.focusIdx]?.key === key ? { borderColor: tk.focus, borderWidth: 2 } : null);

  /* ★★ ONE COMMIT (scanner.ts commitRange / parseScanRange). A field losing the cursor commits quietly; START commits
   *  out loud, from the fields' LIVE text — on the Mac a click on START never ends the field's editing, so START used to
   *  scan the last band committed rather than the one on screen (Stuart, 2026-10-28: fields 110 / 130, scan refused as
   *  "130.000 MHz–110000.000 MHz"). The fields are rewritten from the band afterwards, so a swapped Lo / Hi reads back
   *  in order. */
  const applyRange = (loT: string, hiT: string, o: { lo?: RangeUnit; hi?: RangeUnit; quiet?: boolean } = { quiet: true }) => {
    const done = c.commitRange(loT, hiT, o);
    if (done) syncText();
    return done;
  };
  const startScan = (reachableOnly = false) => {
    if (c.source === 'band' && !applyRange(live.current.loTxt, live.current.hiTxt, {})) return;
    c.start(reachableOnly ? { reachableOnly: true } : {});
  };

  const doIgnore = () => {
    const was = c.current;
    const u = c.ignoreCurrent();
    if (u && was) setUndo({ text: `Ignoring ${freqText(was.frequency)}`, fn: u });
  };

  // ── Rows ─────────────────────────────────────────────────────────────────────────────────────────────────────
  const key = (k: string, label: string, onPress: () => void, o: { on?: boolean; a11y?: string; hint?: string; big?: boolean; dim?: boolean } = {}) => {
    add(k, onPress);
    return (
      <TouchableOpacity key={k} onPress={onPress} activeOpacity={0.7}
        style={[o.big ? s.bigKey : s.chip, o.on && s.chipOn, o.dim && s.dim, hl(k)]}
        accessibilityRole="button" accessibilityLabel={o.a11y ?? label} accessibilityHint={o.hint}
        accessibilityState={o.on !== undefined ? { selected: !!o.on } : undefined}>
        <Text style={[o.big ? s.bigKeyTxt : s.chipTxt, o.on && s.chipTxtOn]}>{label}</Text>
      </TouchableOpacity>
    );
  };
  /** A −/+ stepper that VoiceOver reads as one adjustable control. */
  const stepper = (k: string, label: string, value: string, dec: () => void, inc: () => void, a11y: string) => {
    add(`${k}-`, dec); add(`${k}+`, inc);
    return (
      <View style={s.stepRow} accessible accessibilityRole="adjustable" accessibilityLabel={a11y} accessibilityValue={{ text: value }}
            accessibilityActions={[{ name: 'increment' }, { name: 'decrement' }]}
            onAccessibilityAction={(e) => (e.nativeEvent.actionName === 'increment' ? inc() : dec())}>
        <Text style={s.lbl}>{label}</Text>
        <TouchableOpacity style={[s.chip, s.stepKey, hl(`${k}-`)]} onPress={dec}><Text style={s.chipTxt}>−</Text></TouchableOpacity>
        <Text style={s.val}>{value}</Text>
        <TouchableOpacity style={[s.chip, s.stepKey, hl(`${k}+`)]} onPress={inc}><Text style={s.chipTxt}>+</Text></TouchableOpacity>
      </View>
    );
  };
  const tick = (k: string, label: string, on: boolean, flip: () => void, hint: string) => {
    add(k, flip);
    return (
      <TouchableOpacity key={k} style={[s.tickRow, hl(k)]} onPress={flip} activeOpacity={0.7}
        accessibilityRole="checkbox" accessibilityState={{ checked: on }} accessibilityLabel={label} accessibilityHint={hint}>
        <Text style={[s.tickBox, on && s.tickOn]}>{on ? '☑' : '☐'}</Text>
        <Text style={s.tickTxt}>{label}</Text>
      </TouchableOpacity>
    );
  };

  // ── Status ───────────────────────────────────────────────────────────────────────────────────────────────────
  const stopped = c.state === 'STOPPED' || c.state === 'HOLD';
  const statusMain = !running ? 'READY'
    : c.state === 'PAUSED' ? 'PAUSED'
    : c.state === 'WATCHING' ? `WATCHING${c.source === 'band' ? ` · ${c.watchLive} live` : ''}`   // ★★★ b101 M2: the live list, no hopping
    : `${stateWord(c.state)}${cur ? '  ' : ''}`;
  const statusFreq = cur && running && c.state !== 'PAUSED' ? scanRowText(cur.frequency, curName) : '';
  const statusThr = `${c.needsFloor && cfg.thresholdMode === 'auto' && fam === 'dbfs' ? 'measuring the noise floor…' : thrText}${cfg.thresholdMode === 'auto' ? ' auto' : ''}`;

  const upperBody = (
    <>
      <View style={s.statusRow} accessible accessibilityLiveRegion="polite"
            accessibilityLabel={`${statusMain}${statusFreq ? `, ${statusFreq}` : ''}. Threshold ${statusThr}`}>
        <View style={[s.dot, stopped && s.dotOn, c.state === 'PAUSED' && s.dotWarn]} />
        <Text style={s.state}>{statusMain}</Text>
        <Text style={s.statusFreq} numberOfLines={1} ellipsizeMode="tail">{statusFreq}</Text>
        <Text style={s.thr} numberOfLines={1}>{statusThr}</Text>
      </View>
      {c.state === 'PAUSED' && (
        <Text style={s.banner} accessibilityLiveRegion="assertive">
          {`${c.pauseWhy}${c.unreachable.length ? ` — out of reach: ${c.unreachable.join(', ')}` : ''}. It carries on by itself when they are back.`}
        </Text>
      )}
      {!running && !!c.refusal && (
        <View style={s.bannerBox}>
          <Text style={s.banner}>{`${c.refusal.why}${c.refusal.out.length ? `: ${c.refusal.out.join(', ')}` : ''}`}</Text>
          {c.refusal.okCount > 0 && key('reach', `START WITH ${c.refusal.okCount} REACHABLE`, () => startScan(true),
            { a11y: `Start with the ${c.refusal.okCount} reachable channels`, hint: 'Scans only what this receiver can reach now' })}
        </View>
      )}
      {!!undo && (
        <View style={s.undoRow}>
          <Text style={s.undoTxt}>{undo.text}</Text>
          {key('undo', 'UNDO', () => { undo.fn(); setUndo(null); }, { a11y: 'Undo ignore' })}
        </View>
      )}

      {/* ── the live controls: exactly three, large, plus Start/Stop (and Tag in Manual) ── */}
      <View style={s.liveRow}>
        {key('start', running ? 'STOP' : 'START', () => (running ? c.stop() : startScan()),
          { big: true, on: running, a11y: running ? 'Stop scanning' : 'Start scanning' })}
        {key('hold', c.state === 'HOLD' ? 'RESUME' : 'HOLD', () => c.hold(),
          { big: true, on: c.state === 'HOLD', dim: !running, a11y: c.state === 'HOLD' ? 'Resume scanning' : 'Hold on this frequency',
            hint: 'Stays here; timers freeze. Also the play/pause key.' })}
        {key('skip', 'SKIP', () => c.skip(),
          { big: true, dim: !running, a11y: 'Skip', hint: 'Moves on now and passes this frequency over for a few minutes. Also the next-track key.' })}
        {key('ignore', 'IGNORE', doIgnore,
          { big: true, dim: !running, a11y: 'Ignore this frequency', hint: 'The scan passes it over from now on. Undo is offered.' })}
        {c.source === 'list' && key('tag', 'TAG', p.onTagHere,
          { big: true, a11y: 'Tag this frequency', hint: 'Adds where you are tuned — frequency, mode and passband — to the list' })}
      </View>
      {/* ★★★ 12-21 FINE TUNE on a stop (Stuart: "Fine Tune < [step] >, default 100Hz click step to cycle through
           50/100/250/500/1K"): < > move the stop by the step and it stays the same stop (ScannerController.nudge — not
           tuned away, same voice, the low→high cursor moves with it); the middle key cycles the step (remembered). */}
      {(c.state === 'STOPPED' || c.state === 'HOLD') && c.current && (() => {
        const d = cfg.fineStepHz;
        const dTxt = d >= 1000 ? `${d / 1000}K` : `${d} Hz`;
        const cycle = () => c.setConfig({ fineStepHz: FINE_STEPS[(FINE_STEPS.indexOf(d) + 1) % FINE_STEPS.length] });
        add('fine-', () => c.nudge(-d)); add('finestep', cycle); add('fine+', () => c.nudge(d));
        return (
          <View style={[s.holdRow, s.fineRow]}>
            <Text style={s.lbl}>FINE TUNE</Text>
            <TouchableOpacity style={[s.chip, s.stepKey, hl('fine-')]} onPress={() => c.nudge(-d)}
                              accessibilityRole="button" accessibilityLabel={`Fine tune down ${dTxt}`}><Text style={s.chipTxt}>{'<'}</Text></TouchableOpacity>
            <TouchableOpacity style={[s.chip, hl('finestep')]} onPress={cycle}
                              accessibilityRole="button" accessibilityLabel={`Fine tune step ${dTxt}`} accessibilityHint="Cycles 50 Hz, 100 Hz, 250 Hz, 500 Hz, 1 kHz"><Text style={s.chipTxt}>{dTxt}</Text></TouchableOpacity>
            <TouchableOpacity style={[s.chip, s.stepKey, hl('fine+')]} onPress={() => c.nudge(d)}
                              accessibilityRole="button" accessibilityLabel={`Fine tune up ${dTxt}`}><Text style={s.chipTxt}>{'>'}</Text></TouchableOpacity>
            {/* ★★★ 12-21 TUNING CHECK — what the SSB self-correction hears on this stop (listening / reads / moved) */}
            {(() => { const t = c.ssbCheckText(); return t ? <Text style={s.lbl} numberOfLines={1}>{`TUNING CHECK  ${t}`}</Text> : null; })()}
          </View>
        );
      })()}

      {/* ★★★ HOW LONG IT STAYS — on the panel, in a scanner's words (Stuart 12-20: "there should be hold options of how
       *  long the scanner stays on a contact like a real scanner does"). They were two ticks inside the closed SETTINGS,
       *  "Until the signal stops" + HANG and "Time limit per signal" + LIMIT, and he never found them. Same two settings:
       *  DELAY = the wait after a transmission ends (untilStops + hangMs); OFF only while MAX HOLD is on, and then a stop
       *  lasts the whole MAX HOLD whatever the signal does. MAX HOLD = moves on even if the signal never ends (timeLimit);
       *  OFF = stays until the signal ends. One of the two is always on (setTrigger). */}
      <View style={s.holdRow}>
        {stepper('delay', 'DELAY', cfg.untilStops ? `${(cfg.hangMs / 1000).toFixed(0)} s` : 'OFF',
          () => c.setConfig(!cfg.untilStops ? {}
            : cfg.hangMs > HANG_MIN_MS ? { hangMs: Math.max(HANG_MIN_MS, cfg.hangMs - 1000) }
            : cfg.timeLimit ? setTrigger(cfg, 'untilStops', false) : {}),
          () => c.setConfig(!cfg.untilStops ? setTrigger({ ...cfg, hangMs: HANG_MIN_MS }, 'untilStops', true)
            : { hangMs: Math.min(HANG_MAX_MS, cfg.hangMs + 1000) }),
          'Delay: how long it waits after a transmission ends before moving on')}
        {stepper('maxhold', 'MAX HOLD', cfg.timeLimit ? holdText(cfg.timeLimitMs) : 'OFF',
          () => c.setConfig(!cfg.timeLimit ? {}
            : cfg.timeLimitMs <= MAX_HOLD_STEPS[0] ? setTrigger(cfg, 'timeLimit', false)
            : { timeLimitMs: [...MAX_HOLD_STEPS].reverse().find((v) => v < cfg.timeLimitMs) ?? MAX_HOLD_STEPS[0] }),
          () => c.setConfig(!cfg.timeLimit ? { ...setTrigger(cfg, 'timeLimit', true), timeLimitMs: MAX_HOLD_STEPS[0] }
            : { timeLimitMs: MAX_HOLD_STEPS.find((v) => v > cfg.timeLimitMs) ?? MAX_HOLD_STEPS[MAX_HOLD_STEPS.length - 1] }),
          'Max hold: the longest it stays on one signal, even if it never ends')}
      </View>
      {/* ★★★ 12-21 SQUELCH — the AUDIO BOX's AUTO SQUELCH and ABOVE NOISE, the same state (Stuart: "have the auto squelch
           level above floor setting in the scanner window and that can be the driver of when the scanner stops … that
           control actually works quite well"). On: a stop holds while the squelch is open and DELAY starts when it shuts;
           it tracks each channel's own quiet level, so the moving floor cannot fool it. Only where the receiver gives
           the reading it needs (as the audio box). */}
      {p.sqlAutoOk && p.onSqlAuto && (
        <View style={s.holdRow}>
          {key('sqlauto', p.sqlAuto ? 'AUTO SQUELCH ●' : 'AUTO SQUELCH', () => p.onSqlAuto!(!p.sqlAuto),
            { on: !!p.sqlAuto, a11y: 'Auto squelch', hint: 'The audio squelch decides: it holds a stop while open, the delay starts when it shuts' })}
          {p.sqlAuto && p.onSqlMargin && stepper('sqlmargin', 'ABOVE NOISE', `+${Math.round(p.sqlMargin ?? 7)} dB`,
            () => p.onSqlMargin!(Math.max(4, Math.round(p.sqlMargin ?? 7) - 1)),
            () => p.onSqlMargin!(Math.min(20, Math.round(p.sqlMargin ?? 7) + 1)),
            'Above noise: how far over each channel\'s own quiet level the squelch opens')}
        </View>
      )}
    </>
  );
  const lowerBody = (
    <>
      {/* ── the source ── */}
      {c.source === 'band' && (
        <View style={s.section} onLayout={(e) => { bandSecY.current = e.nativeEvent.layout.y; }}>
          <View style={s.fieldRow}>
            <Text style={s.lbl}>LO</Text>
            {void add('lo', () => loField.open())}
            <TextInput ref={loRef} {...loField.fieldProps} style={[s.input, hl('lo')]} value={loTxt} keyboardType="decimal-pad" placeholder="MHz" placeholderTextColor={tk.muted}
              onChangeText={setLoTxt} onEndEditing={() => applyRange(live.current.loTxt, live.current.hiTxt)} accessibilityLabel="Lowest frequency, megahertz" />
            {/* ★ The unit stays on screen once a number is in — the placeholder alone vanished, and "110000" (kHz) became 110 GHz. */}
            <Text style={s.unit}>MHz</Text>
            <Text style={s.lbl}>HI</Text>
            {void add('hi', () => hiField.open())}
            <TextInput ref={hiRef} {...hiField.fieldProps} style={[s.input, hl('hi')]} value={hiTxt} keyboardType="decimal-pad" placeholder="MHz" placeholderTextColor={tk.muted}
              onChangeText={setHiTxt} onEndEditing={() => applyRange(live.current.loTxt, live.current.hiTxt)} accessibilityLabel="Highest frequency, megahertz" />
            <Text style={s.unit}>MHz</Text>
            {key('bands', showBands ? 'BANDS ▴' : 'BANDS ▾', () => setShowBands((v) => !v),
              { on: showBands, a11y: 'Band list', hint: 'Fills the range, step and mode for a band in one tap' })}
          </View>
          {/* ★★ 12-21 RIGHT UNDER THE KEY, ITS OWN SCROLLING LIST (Stuart: "when the scanner window is in small mode you dont
               see them open up, it has caught me out every time this evening") — it used to open below STEP and the mode
               keys, out of sight in SMALL. ~3 rows tall, scrolls inside; the panel brings it into view as it opens. */}
          {showBands && (
            <ScrollView style={s.bandList} nestedScrollEnabled keyboardShouldPersistTaps="handled"
                        onLayout={(e) => { if (p.split) return; const y = bandSecY.current + e.nativeEvent.layout.y; requestAnimationFrame(() => outerRef.current?.scrollTo({ y: Math.max(0, y - 48), animated: true })); }}>
              <View style={s.chipWrap}>
                {p.bands.map((b) => key(`band:${b.name}`, b.name, () => { c.setBand(b.spec); setShowBands(false); },
                  { a11y: `${b.name}, ${freqText(b.spec.loHz)} to ${freqText(b.spec.hiHz)}, ${modeText(b.spec.mode)}` }))}
              </View>
            </ScrollView>
          )}
          {stepper('step', 'STEP', step ? `${(step / 1000).toFixed(step % 1000 ? 2 : 0)} kHz` : '—',
            () => { const i = STEPS.findIndex((x) => x >= (step ?? 25000)); const n = STEPS[Math.max(0, i - 1)]; c.setBand({ ...(c.band ?? { loHz: 0, hiHz: 0, mode: 'am' as SDRMode, stepHz: n }), stepHz: n }); },
            () => { const i = STEPS.findIndex((x) => x > (step ?? 25000)); const n = STEPS[i < 0 ? STEPS.length - 1 : i]; c.setBand({ ...(c.band ?? { loHz: 0, hiHz: 0, mode: 'am' as SDRMode, stepHz: n }), stepHz: n }); },
            'Scan step')}
          <View style={s.chipRow}>
            {MODES.map((m) => key(`mode:${m}`, modeText(m), () => c.setBand({ ...(c.band ?? { loHz: 0, hiHz: 0, stepHz: 25000, mode: m }), mode: m }),
              { on: c.band?.mode === m, a11y: `Mode ${modeText(m)}` }))}
          </View>
        </View>
      )}
      {c.source === 'bookmarks' && (
        <View style={s.section}>
          {p.bookmarkGroups.length ? (
            <View style={s.chipWrap}>
              {p.bookmarkGroups.map((g) => key(`grp:${g}`, g || 'UNGROUPED', () => p.onBookmarkGroup(g),
                { on: p.bookmarkGroup === g, a11y: `Bookmark group ${g || 'ungrouped'}` }))}
            </View>
          ) : <Text style={s.note}>No bookmarks on this receiver yet — save some, or use MANUAL to tag as you go.</Text>}
          {tagRows(c.tags, false)}
        </View>
      )}
      {c.source === 'list' && (
        <View style={s.section}>
          {c.tags.length ? tagRows(c.tags, true)
            : <Text style={s.note}>Tune to a conversation and press TAG. Tag another — any band, any mode — then START: the scanner hops between them and dwells on whichever is talking.</Text>}
        </View>
      )}

      {/* ── found (band) ── */}
      {c.source === 'band' && (found.live.length > 0 || found.ignored.length > 0) && (
        <View style={s.section}>
          <Text style={s.head}>FOUND</Text>
          {found.live.map((f, i) => foundRow(f, i, false))}
          {found.ignored.length > 0 && <Text style={s.head}>IGNORED</Text>}
          {found.ignored.map((f, i) => foundRow(f, 1000 + i, true))}
        </View>
      )}

      {/* ── settings ── */}
      <View style={s.section}>
        {key('settings', showSettings ? 'SETTINGS ▴' : 'SETTINGS ▾', () => setShowSettings((v) => !v), { on: showSettings, a11y: 'Scanner settings' })}
        {showSettings && (
          <>
            {tick('auto', `Auto threshold (noise + ${cfg.marginDb} dB)`, cfg.thresholdMode === 'auto',
              () => c.setConfig({ thresholdMode: cfg.thresholdMode === 'auto' ? 'manual' : 'auto' }),
              'Stops on anything clearly above the noise. Untick to set your own level in your meter\'s units')}
            {cfg.thresholdMode === 'manual' && stepper('thr', 'STOP AT', formatReading(p.meterMode, cfg.threshold[fam]),
              () => bumpThr(-1), () => bumpThr(1), 'Stop threshold')}
            {p.voiceSkim && tick('voice', 'Voice only (SSB)', cfg.voiceOnly, () => c.setConfig({ voiceOnly: !cfg.voiceOnly }),
              'On SSB, stops only on confirmed speech from the server\'s voice skimmer — never a carrier, data or noise')}
            {p.canRecord && tick('rec', 'Record on stop', cfg.recordOnStop, () => c.setConfig({ recordOnStop: !cfg.recordOnStop }),
              'Each stop is recorded to the Recordings list')}
          </>
        )}
      </View>

      {/* ── presets ── */}
      <View style={s.section}>
        <Text style={s.head}>SCANS</Text>
        {saving !== null ? (
          <View style={s.fieldRow}>
            {void add('name', () => nameField.open())}
            <TextInput ref={nameRef} {...nameField.fieldProps} style={[s.input, s.grow, hl('name')]} value={saving} onChangeText={setSaving} autoFocus placeholder="Name"
              placeholderTextColor={tk.muted} accessibilityLabel="Name for this scan"
              onSubmitEditing={() => { if (saving.trim()) p.onSavePreset(saving.trim()); setSaving(null); }} />
            {key('save-ok', 'SAVE', () => { if (saving.trim()) p.onSavePreset(saving.trim()); setSaving(null); }, { a11y: 'Save this scan' })}
            {key('save-x', 'CANCEL', () => setSaving(null))}
          </View>
        ) : key('save', 'SAVE AS SCAN…', () => setSaving(''), { a11y: 'Save as scan', hint: 'Keeps the mode, list, ignores and settings under a name' })}
        {p.presets.map((pr) => (
          <View key={pr.id} style={s.presetRow}>
            <Text style={s.presetName} numberOfLines={1}>{pr.name}{pr.bundled ? '  ·  starter' : ''}</Text>
            {key(`load:${pr.id}`, 'LOAD', () => p.onLoadPreset(pr), { a11y: `Load ${pr.name}` })}
            {pr.bundled ? key(`clone:${pr.id}`, 'CLONE', () => p.onClonePreset(pr), { a11y: `Copy ${pr.name} to edit` })
              : key(`del:${pr.id}`, 'DELETE', () => p.onDeletePreset(pr.id), { a11y: `Delete ${pr.name}` })}
          </View>
        ))}
      </View>
    </>
  );

  function bumpThr(d: number) {
    if (p.meterMode === 'smeter') {
      const det = sMeterDetents();
      const cur0 = snapSMeter(cfg.threshold.dbfs);
      const i = det.indexOf(cur0);
      const n = det[Math.max(0, Math.min(det.length - 1, i + d))];
      c.setConfig({ threshold: { ...cfg.threshold, dbfs: n } });
    } else {
      c.setConfig({ threshold: { ...cfg.threshold, [fam]: cfg.threshold[fam] + d } });
    }
  }

  function tagRows(tags: ScanTag[], editable: boolean) {
    return tags.map((t) => {
      const nm = p.nameFor(t.frequency, nameTolerance(t)) ?? t.label;
      const live = c.current?.tagId === t.id && stopped;
      const text = `${scanRowText(t.frequency, nm && nm !== defaultTagLabel(t) ? nm : undefined)} ${modeText(t.mode)}`;
      const sk = `tag:${t.id}`;
      add(sk, () => p.onTune(t.frequency, t.mode));
      return (
        <View key={t.id} style={[s.row, live && s.rowLive, t.lockedOut && s.dim]}>
          {/* ★ The coverage dot (§7.2): amber = checked periodically (probe). M2/M3 turn it green ("watched live"). */}
          <View style={[s.cov]} accessibilityElementsHidden />
          <TouchableOpacity style={[s.rowMain, hl(sk)]} onPress={() => p.onTune(t.frequency, t.mode)} activeOpacity={0.7}
            accessibilityRole="button"
            accessibilityLabel={`${text}${t.priority ? ', priority' : ''}${t.lockedOut ? ', ignored' : ''}, checked periodically`}
            accessibilityHint="Tunes to it">
            <Text style={s.rowTxt} numberOfLines={1} ellipsizeMode="tail">{text}</Text>
          </TouchableOpacity>
          {key(`star:${t.id}`, t.priority ? '★' : '☆', () => c.toggleStar(t.id),
            { on: !!t.priority, a11y: t.priority ? 'Priority on' : 'Priority off', hint: 'A starred channel interrupts whatever is playing when it goes live' })}
          {key(`ign:${t.id}`, t.lockedOut ? 'UN-IGNORE' : 'IGNORE', () => c.toggleTagIgnored(t.id),
            { on: !!t.lockedOut, a11y: t.lockedOut ? 'Un-ignore' : 'Ignore' })}
          {editable && key(`del:${t.id}`, '✕', () => c.removeTag(t.id), { a11y: 'Remove from the list' })}
        </View>
      );
    });
  }

  function foundRow(f: FoundSignal, i: number, ignored: boolean) {
    const nm = p.nameFor(f.frequency, nameTolerance({ bwLow: 0, bwHigh: 0 }, step));
    const text = scanRowText(f.frequency, nm);
    const hint = !ignored && c.ignoreHint(f);
    const open = openRow === i;
    const rk = `found:${f.frequency}`;
    add(rk, () => setOpenRow(open ? null : i));
    return (
      <View key={rk + (ignored ? 'i' : '')}>
        <View style={[s.row, ignored && s.dim, c.current?.frequency === f.frequency && stopped && s.rowLive]}>
          <TouchableOpacity style={[s.rowMain, hl(rk)]} onPress={() => setOpenRow(open ? null : i)} activeOpacity={0.7}
            accessibilityRole="button"
            accessibilityLabel={`${text}, heard ${f.hits} ${f.hits === 1 ? 'time' : 'times'}${hint ? ', keeps stopping the scan' : ''}${ignored ? ', ignored' : ''}`}
            accessibilityHint="Shows tune, tag and bookmark">
            {/* ★★ THE NAME TRUNCATES, IGNORE NEVER MOVES (Stuart's layout): flex 1 + minWidth 0 + one line with an ellipsis
                here, and the key beside it does not shrink — so at 390 pt a long name ends "…" and Ignore stays. */}
            <Text style={s.rowTxt} numberOfLines={1} ellipsizeMode="tail">{text}</Text>
          </TouchableOpacity>
          {ignored
            ? key(`unign:${f.frequency}`, 'UN-IGNORE', () => c.unignore(f.frequency), { a11y: `Un-ignore ${freqText(f.frequency)}` })
            : key(`ignf:${f.frequency}`, hint ? 'IGNORE?' : 'IGNORE', () => {
                const u = c.ignoreTarget({ frequency: f.frequency });
                setUndo({ text: `Ignoring ${freqText(f.frequency)}`, fn: u });
              }, { on: hint, a11y: `Ignore ${freqText(f.frequency)}`, hint: 'The scan passes it over from now on' })}
        </View>
        {open && (
          <View style={s.subRow}>
            <Text style={s.meta}>{`${f.hits}× · ${ago(f.lastHeard)}`}</Text>
            {key(`ftune:${f.frequency}`, 'TUNE', () => p.onTune(f.frequency, f.mode), { a11y: 'Tune to it' })}
            {key(`ftag:${f.frequency}`, '→ TAG', () => p.onTagFound(f), { a11y: 'Add to the manual list' })}
            {key(`fbm:${f.frequency}`, '→ BOOKMARK', () => p.onBookmark(f.frequency, f.mode, nm), { a11y: 'Save as a bookmark' })}
          </View>
        )}
      </View>
    );
  }

  // ★ The nav list is rebuilt on every render (the items above register themselves in draw order); the box reads it at key time.
  p.navRef.current = { len: items.length, press: (i: number) => items[i]?.press() };

  /* ★ beta96 half-open: the lower half drawn by the lower panel's outlet — handed over after every render (it closes over
   *  this render's state), and taken back when the split goes. */
  const split = p.split;
  useLayoutEffect(() => {
    if (!split) return;
    split.slot.set(
      <ScrollView style={[s.body, split.lowerStyle]} contentContainerStyle={[s.bodyIn, s.lowerIn, scrollLane]}
                  keyboardShouldPersistTaps="handled">
        {lowerBody}
      </ScrollView>);
  });
  useLayoutEffect(() => (split ? () => split.slot.set(null) : undefined), [split?.slot]);   // eslint-disable-line react-hooks/exhaustive-deps

  return (
    <ScrollView ref={outerRef} style={[s.body, p.bodyStyle]} contentContainerStyle={[s.bodyIn, scrollLane]}
                keyboardShouldPersistTaps="handled">
      {upperBody}
      {!split && lowerBody}
    </ScrollView>
  );
}

function ago(t: number): string {
  const sec = Math.max(0, Math.round((Date.now() - t) / 1000));
  if (sec < 10) return 'now';
  if (sec < 90) return `${sec} s ago`;
  return `${Math.round(sec / 60)} min ago`;
}

const F = DECODER_FONT;
const makeStyles = (T: DecoderTokens) => StyleSheet.create({
  body:      { flexGrow: 0 },
  bodyIn:    { paddingHorizontal: 10, paddingBottom: 10, gap: 6 },
  lowerIn:   { paddingTop: 8 },   // ★ beta96 the lower panel has no header above it
  statusRow: { flexDirection: 'row', alignItems: 'center', gap: 8, minHeight: 26 },
  dot:       { width: 8, height: 8, borderRadius: 4, backgroundColor: T.dotIdle },
  dotOn:     { backgroundColor: T.dotOn },
  dotWarn:   { backgroundColor: T.warn },
  state:     { fontFamily: F, fontSize: 12, letterSpacing: 1, color: T.label },
  statusFreq: { flex: 1, minWidth: 0, fontFamily: F, fontSize: 13, color: T.value },
  thr:       { flexShrink: 0, fontFamily: F, fontSize: 11, color: T.muted },
  banner:    { fontFamily: F, fontSize: 12, lineHeight: 17, color: T.warn },
  bannerBox: { gap: 6 },
  undoRow:   { flexDirection: 'row', alignItems: 'center', gap: 8 },
  undoTxt:   { flex: 1, fontFamily: F, fontSize: 12, color: T.value },
  liveRow:   { flexDirection: 'row', flexWrap: 'wrap', gap: 6 },
  holdRow:   { flexDirection: 'row', flexWrap: 'wrap', gap: 16, marginTop: 8 },
  // ★ The live controls are LARGE targets (brief §7.1) — 44 pt, the platform minimum.
  bigKey:    { minHeight: 44, minWidth: 64, flexGrow: 1, justifyContent: 'center', alignItems: 'center', paddingHorizontal: 10,
               borderRadius: 8, borderWidth: 1, borderColor: T.chipBorder },
  bigKeyTxt: { fontFamily: F, fontSize: 13, letterSpacing: 1, color: T.keyText },
  section:   { gap: 6, paddingTop: 4, borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: T.divider },
  head:      { fontFamily: F, fontSize: 11, letterSpacing: 1.5, color: T.label, marginTop: 2 },
  note:      { fontFamily: F, fontSize: 12, lineHeight: 17, color: T.muted },
  fieldRow:  { flexDirection: 'row', alignItems: 'center', gap: 6 },
  lbl:       { fontFamily: F, fontSize: 11, letterSpacing: 1, color: T.rowLabel },
  unit:      { fontFamily: F, fontSize: 11, color: T.rowLabel, marginLeft: -2 },
  val:       { fontFamily: F, fontSize: 13, color: T.value, minWidth: 64, textAlign: 'center' },
  input:     { minWidth: 72, flexShrink: 1, height: 34, paddingHorizontal: 8, borderRadius: 6, borderWidth: 1, borderColor: T.chipBorder,
               fontFamily: F, fontSize: 13, color: T.value },
  grow:      { flex: 1 },
  stepRow:   { flexDirection: 'row', alignItems: 'center', gap: 6 },
  stepKey:   { minWidth: 40, alignItems: 'center' },
  chipRow:   { flexDirection: 'row', flexWrap: 'wrap', gap: 6 },
  chipWrap:  { flexDirection: 'row', flexWrap: 'wrap', gap: 6 },
  /** ★ 12-21 the band list: about three rows of keys, then it scrolls (SMALL showed none of it). */
  fineRow:   { alignItems: 'center', gap: 8 },
  bandList:  { maxHeight: 128, marginTop: 6, marginBottom: 4 },
  chip:      { minHeight: 32, justifyContent: 'center', paddingHorizontal: 10, borderRadius: 6, borderWidth: 1, borderColor: T.chipBorder, flexShrink: 0 },
  chipOn:    { borderColor: T.chipBorderAct, backgroundColor: T.chipBgAct },
  chipTxt:   { fontFamily: F, fontSize: 11, letterSpacing: 1, color: T.keyText },
  chipTxtOn: { color: T.keyTextAct },
  dim:       { opacity: 0.45 },
  tickRow:   { flexDirection: 'row', alignItems: 'center', gap: 8, minHeight: 36, borderRadius: 6, borderWidth: 1, borderColor: 'transparent' },
  tickBox:   { fontSize: 18, color: T.keyText },
  tickOn:    { color: T.keyTextAct },
  tickTxt:   { flex: 1, fontFamily: F, fontSize: 13, color: T.value },
  row:       { flexDirection: 'row', alignItems: 'center', gap: 6, minHeight: 36 },
  rowLive:   { backgroundColor: T.selectedBg },
  // ★ minWidth 0 is what lets the text shrink inside a row (RN's flex default would push the keys off the edge).
  rowMain:   { flex: 1, minWidth: 0, justifyContent: 'center', minHeight: 32, borderRadius: 6, borderWidth: 1, borderColor: 'transparent', paddingHorizontal: 4 },
  rowTxt:    { fontFamily: F, fontSize: 13, color: T.value },
  cov:       { width: 7, height: 7, borderRadius: 4, backgroundColor: T.warn },
  subRow:    { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 6, paddingLeft: 12, paddingBottom: 4 },
  meta:      { fontFamily: F, fontSize: 11, color: T.muted, marginRight: 4 },
  presetRow: { flexDirection: 'row', alignItems: 'center', gap: 6 },
  presetName: { flex: 1, minWidth: 0, fontFamily: F, fontSize: 13, color: T.value },
});
