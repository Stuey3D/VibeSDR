/**
 * ControllersCard — ★★★ beta98 "MAP CONTROLS TO VIBESDR" in the app: the same card as the web page's (web/client/src/
 * controllers.ts), drawn from the same shared logic (src/utils/controllers/wizard.ts — the wizard's steps and words, the
 * IF … THEN rules, the controls list, the suggested layout) and the app's engine (src/services/appControllers.ts).
 *
 *  • Plug in → a known controller just works (its preset); an unknown one: QUICK SETUP ("Move every control once") →
 *    "Here's a suggested layout. Try it, or set it up yourself."
 *  • MAP A CONTROL → "Move a control or press a button on your device." → "What should it do?" (the short list; MORE…
 *    is everything, searchable) → "Success: control mapped." → the other direction.
 *  • YOUR CONTROLLER: every control seen, a live light, what it does; tap one to map it.
 *  • ADVANCED (folded): map by type (slider range, encoder style), the rules with DELETE and SPEED / ACCELERATION,
 *    presets, the screen and lights, START AGAIN, UNDO.
 * ★ Mounted once at the root (App.tsx) beside the controller guide; opened by the menu's CONTROLLERS… key.
 * ★ The popups' chassis, as PadGuide: PopupScrim, the card opaque with Transparency OFF, dome keys on silver / black.
 */
import React, { useCallback, useEffect, useMemo, useReducer, useRef, useState } from 'react';
import { Modal, PermissionsAndroid, Platform, Pressable, ScrollView, Share, StyleSheet, Text, TextInput, View } from 'react-native';
import * as DocumentPicker from 'expo-document-picker';
import * as FileSystem from 'expo-file-system/legacy';
import { SafeAreaProvider, useSafeAreaInsets } from 'react-native-safe-area-context';
import { useTheme } from '../contexts/ThemeContext';
import { NavCtx, NavRing, NavRow, RowCtx, noteTouchInteraction, useNavButton, useNavFocus, usePanelNav } from './PanelNav';
import { usePopupStyles, usePopupTheme, usePopupSurface, usePopupFrame, onMetal, engraveText,
         PopupKey, PopupPlate, PopupScrim, PopupWindow, POPUP_FONT, scrollLane, type PopupTokens } from './PopupShell';
import { appControllers, addControllersCardListener } from '../services/appControllers';
import { ruleText as ruleTextRaw, quickActions, suggestLayout, rowTargets, plainControlName, plainDetected, controlName, TYPE_WORDS,
         WHEN_CHOICES, type Action, type ControlRow, type CtlType, type Detected } from '../utils/controllers/wizard';
import { srcLabel, exportProfile, exportAll, importJson, type Binding } from '../utils/controllers/engine';
import { PRESETS, presetFor, presetProfile } from '../utils/controllers/presets';
import { FINE_SENS, FINE_SENS_LABEL } from '../utils/fineBySpeed';
import { tunesByTurning } from '../utils/controllers/encoderFine';
import { VIBESDR_DISPLAY } from '../utils/controllers/output';

const CARD_BG = 'rgba(8,6,2,0.98)';

/* ★★ beta98 THE CARD ON A D-PAD / TV REMOTE / KEYBOARD (test_nav_coverage): every key and every "Your controller" row
 *  registers with the card's PanelNav (up / down / left / right step them in reading order, Enter presses, a ring shows
 *  where you are). Key is a MODULE-level component (an inline one remounted every render and lost its focus); the
 *  card's styles reach it through CcCtx. */
type CcStyle = { pt: ReturnType<typeof usePopupTheme>; s: ReturnType<typeof usePopupStyles<ReturnType<typeof makeS>>>; font: string };
const CcCtx = React.createContext<CcStyle | null>(null);
type KeyProps = { label: string; on?: boolean; onPress: () => void; danger?: boolean };
/** A row of its own unless its caller already put it in one (Toggle's rule in AudioSheet). */
function inRow(el: React.ReactElement, row: number) { return row >= 0 ? el : <NavRow>{el}</NavRow>; }
function Key(p: KeyProps) { return inRow(<KeyIn {...p} />, React.useContext(RowCtx)); }
function KeyIn({ label, on, onPress, danger }: KeyProps) {
  const c = React.useContext(CcCtx)!;
  const { pt, s } = c;
  const { focused, viewRef } = useNavButton(onPress);
  const { ring } = useNavFocus();
  return pt.metal
    ? <PopupKey ref={viewRef} label={label} active={on} primary={on} danger={danger} onPress={onPress} height={34} style={s.keyMetal} focused={focused} />
    : <Pressable ref={viewRef} onPress={onPress} accessibilityRole="button"
                 style={[s.key, on ? { borderColor: pt.gold.selBorder, backgroundColor: pt.ink.keyBgAct } : { borderColor: pt.ink.keyBorder }]}>
        <Text style={[s.keyTxt, { fontFamily: c.font, color: danger ? '#ff6b5a' : on ? pt.gold.sel : pt.ink.key }]}>{label}</Text>
        <NavRing on={focused} color={ring} radius={8} />
      </Pressable>;
}
/** A pressable row (the live "Your controller" list), registered like a key. */
function NavPress({ onPress, style, children }: { onPress: () => void; style: object; children: React.ReactNode }) {
  return inRow(<NavPressIn onPress={onPress} style={style}>{children}</NavPressIn>, React.useContext(RowCtx));
}
function NavPressIn({ onPress, style, children }: { onPress: () => void; style: object; children: React.ReactNode }) {
  const { focused, viewRef } = useNavButton(onPress);
  const { ring } = useNavFocus();
  return <Pressable ref={viewRef} accessibilityRole="button" onPress={onPress} style={style}>{children}<NavRing on={focused} color={ring} radius={8} /></Pressable>;
}

export default function ControllersCard() {
  const [open, setOpen] = useState(false);
  const [dev0, setDev0] = useState<string | undefined>(undefined);
  useEffect(() => {
    const l = addControllersCardListener((o, d) => { setOpen(o); if (d) setDev0(d); });
    // ★ an unknown controller sends something: offer to set it up (the card opens on it, in scan mode)
    const ac = appControllers();
    const off = ac.onOffer((d) => { setDev0(d); setOpen(true); });
    return () => { l.remove(); off(); };
  }, []);
  if (!open) return null;
  return <SafeAreaProvider><Card initialDev={dev0} onClose={() => setOpen(false)} /></SafeAreaProvider>;
}

function Card({ initialDev, onClose }: { initialDev?: string; onClose: () => void }) {
  const ac = appControllers();
  const { theme: t } = useTheme();
  const s = usePopupStyles(makeS);
  const pt = usePopupTheme();
  const surf = usePopupSurface();
  const metalFrame = usePopupFrame(16, false);
  const insets = useSafeAreaInsets();
  const ff = pt.metal ? POPUP_FONT : t.font;
  const ink = pt.metal ? pt.winText : pt.ink.text;
  const dim = pt.metal ? pt.winDim : pt.ink.textDim;
  const green = pt.ink.focus;
  const amber = pt.gold.amber;
  const [, redraw] = useReducer((n: number) => n + 1, 0);
  useEffect(() => ac.subscribe(redraw), [ac]);
  // ★ the activity lights fade: a gentle redraw while the card is open
  useEffect(() => { const id = setInterval(redraw, 250); return () => clearInterval(id); }, []);
  const [dev, setDev] = useState<string | null>(initialDev ?? null);
  const [advanced, setAdvanced] = useState(false);
  const [more, setMore] = useState(false);
  const [q, setQ] = useState('');
  const [scan, setScan] = useState<boolean>(!!initialDev && !ac.engine.hasProfile(initialDev));
  const [suggest, setSuggest] = useState(false);
  const [when, setWhen] = useState('');
  const [macName, setMacName] = useState('');
  const [msg, setMsg] = useState('');
  const [bt, setBt] = useState<string>('');
  /** ★★ Bluetooth MIDI just in time: the system prompt with its reason, once (appControllers.ensureBluetooth). */
  const connect = useCallback(async () => {
    ac.start();
    const r = await ac.ensureBluetooth(async () => {
      if (Platform.OS !== 'android' || Number(Platform.Version) < 31) return true;
      const res = await PermissionsAndroid.request('android.permission.BLUETOOTH_CONNECT' as any, {
        title: 'Bluetooth MIDI controllers',
        message: 'VibeSDR asks for Bluetooth only to use a paired Bluetooth MIDI controller. USB controllers work without it.',
        buttonPositive: 'Allow', buttonNegative: 'Not now' });
      return res === PermissionsAndroid.RESULTS.GRANTED;
    });
    setBt(r);
  }, [ac]);
  // ★ connected in an earlier session: the card's first look asks too (once ever — a refusal is remembered)
  useEffect(() => { if (ac.started && !bt) void connect(); }, []);
  // ★ the controls list listens to a pad's buttons while it fills ("Move every control once")
  useEffect(() => { ac.setScanning(scan && dev ? dev : null); return () => ac.setScanning(null); }, [scan, dev, ac]);
  const undo = useRef<string[]>([]);
  const snap = () => { undo.current.push(ac.snapshot()); if (undo.current.length > 20) undo.current.shift(); };
  const w = ac.wizard;
  const close = useCallback(() => { if (w.active || w.step !== 'move') w.cancel(); ac.engine.identify = false; onClose(); }, [ac, w, onClose]);

  // the devices: MIDI ports with an input, and any with a profile
  const devs = useMemo(() => {
    const names = new Set<string>();
    for (const d of ac.devices) if (d.input) names.add(d.name);
    for (const d of Object.keys(ac.engine.store.devices)) if (ac.engine.store.devices[d].bindings.length || d === dev) names.add(d);
    return [...names];
  }, [ac.devices, ac.engine.store, dev, ac.lastInput]);
  const sel = dev && devs.includes(dev) ? dev : devs[0] ?? null;
  useEffect(() => { if (ac.lastInput && (scan || !sel)) setDev(ac.lastInput.dev); }, [ac.lastInput?.at]);
  const rows = sel ? ac.engine.inventory.rows(sel) : [];
  const nameOf = (r: ControlRow) => r.name ?? (advanced ? controlName(r.src, r.type, r.src2) : plainControlName(rows, r));
  const ruleText = (b: Binding) => ruleTextRaw(b, ac.registry, (x) => { const r = sel ? ac.engine.inventory.rowOf(sel, x.src) : undefined; return r ? nameOf(r) : undefined; });

  const cc = useMemo<CcStyle>(() => ({ pt, s, font: t.font }), [pt, s, t.font]);
  const { navCtx, scrollProps } = usePanelNav(true);
  const T = ({ children, style }: { children: React.ReactNode; style?: object }) => <Text style={[s.txt, { fontFamily: ff, color: ink }, style]}>{children}</Text>;

  const body: React.ReactNode[] = [];
  if (!ac.supported) {
    body.push(<T key="ns" style={{ color: dim }}>MIDI controllers need the full VibeSDR app (this build has no MIDI). The web page in Chrome or Edge has them too.</T>);
  } else if (!ac.started) {
    body.push(<View key="cn" style={s.box}><T>Plug in a MIDI controller — knobs, faders, jog wheels, a DIY box — and drive the receiver with it.</T>
      <Key label="CONNECT MIDI CONTROLLERS" on onPress={() => { void connect(); }} /></View>);
  }
  if (ac.started && (bt === 'refused' || bt === 'off')) {
    body.push(<T key="bt" style={{ color: dim }}>{bt === 'off'
      ? 'Bluetooth is switched off, so Bluetooth MIDI controllers are off. USB MIDI controllers still work.'
      : 'Bluetooth MIDI is off (no permission). USB MIDI controllers still work. To use a paired Bluetooth controller, allow Nearby devices for VibeSDR in Android Settings.'}</T>);
  }
  if (devs.length) body.push(<View key="dv" style={s.row}>{devs.map((d) => <Key key={d} label={d} on={d === sel} onPress={() => { setDev(d); setScan(false); setSuggest(false); }} />)}</View>);
  else if (ac.started) body.push(<T key="nd" style={{ color: dim }}>No MIDI controller found. Plug one in (USB, or Bluetooth paired in Settings).</T>);

  if (sel && (w.step !== 'move' || w.active)) {
    // ── the wizard ──
    const box: React.ReactNode[] = [<Text key="h" style={[s.h3, { fontFamily: ff, color: amber }]}>MAP CONTROLS TO VIBESDR</Text>];
    if (w.step === 'type') {
      box.push(<T key="t">{w.words()}</T>, <View key="k" style={s.row}>{(['button', 'encoder', 'slider', 'axis'] as CtlType[]).map((ty) => <Key key={ty} label={TYPE_WORDS[ty]} onPress={() => { snap(); w.begin(ty); }} />)}</View>);
    } else if (w.step === 'assign' && w.detected) {
      const d = w.detected;
      box.push(<T key="d" style={{ color: green }}>{advanced ? d.words : plainDetected(d)}</T>,
               <T key="q" style={s.bold}>{d.type === 'slider' && !d.dir ? w.words() : 'What should it do?'}</T>);
      const pick = (a: Action) => w.assign(a, when || undefined);
      if (advanced) {
        const modes = (ac.registry.get('mode')?.options?.() ?? []).map((m) => [`mode:${m.toLowerCase()}`, `mode is ${m}`] as [string, string]);
        box.push(<Text key="wh" style={[s.h4, { color: dim, fontFamily: ff }]}>WHEN</Text>,
                 <View key="whk" style={s.row}>{[...WHEN_CHOICES, ...modes].map(([v, l]) => <Key key={v || 'always'} label={l} on={when === v} onPress={() => setWhen(v)} />)}</View>);
      }
      const quick = quickActions(d, ac.registry);
      if (!more && quick.length) {
        box.push(<View key="qa" style={s.row}>{quick.map((a, i) => <Key key={i} label={a.label} onPress={() => pick(a)} />)}</View>,
                 <Key key="m" label="MORE…" onPress={() => setMore(true)} />);
      } else {
        box.push(<TextInput key="s" value={q} onChangeText={setQ} placeholder="Search (e.g. noise reduction)" placeholderTextColor={dim}
                            style={[s.search, { color: ink, borderColor: pt.ink.keyBorder, fontFamily: ff }]} autoCorrect={false} autoCapitalize="none" />);
        for (const [cat, list] of w.actions(q)) {
          box.push(<Text key={'c' + cat} style={[s.h4, { color: dim, fontFamily: ff }]}>{cat}</Text>,
                   <View key={'l' + cat} style={s.row}>{list.slice(0, 40).map((a, i) => <Key key={i} label={a.label} onPress={() => pick(a)} />)}</View>);
        }
      }
    } else if (w.step === 'done' && w.rule) {
      box.push(<T key="ok" style={{ color: green, fontWeight: '700' }}>{w.words()}</T>, <T key="r">{ruleText(w.rule)}</T>,
        <View key="k" style={s.row}>
          {w.detected?.dir ? <Key label="MAP THE OTHER DIRECTION" on onPress={() => { setMore(false); setQ(''); w.otherDirection(); }} /> : null}
          <Key label="MAP ANOTHER CONTROL" on={!w.detected?.dir} onPress={() => { setMore(false); setQ(''); w.begin(null); }} />
          <Key label="DONE" onPress={() => w.cancel()} />
        </View>);
    } else {
      box.push(<T key="st" style={s.step}>{w.words()}</T>, <T key="l" style={{ color: dim }}>Listening…</T>);
    }
    if (w.step !== 'done') box.push(<Key key="x" label="CANCEL" onPress={() => { w.cancel(); undo.current.pop(); }} />);
    body.push(<View key="wz" style={s.box}>{box}</View>);
  } else if (sel && scan) {
    body.push(<View key="sc" style={s.box}><Text style={[s.h3, { fontFamily: ff, color: amber }]}>Move every control once.</Text>
      <T style={{ color: dim }}>Turn each wheel and knob, slide each fader, press each button. They appear below as you go.</T>
      <T style={s.bold}>{rows.length} control{rows.length === 1 ? '' : 's'} found</T>
      <View style={s.row}><Key label="DONE" on onPress={() => { setScan(false); setSuggest(true); }} /><Key label="CANCEL" onPress={() => setScan(false)} /></View></View>);
  } else if (sel && suggest) {
    const sug = suggestLayout(rows, ac.registry);
    body.push(<View key="sg" style={s.box}><Text style={[s.h3, { fontFamily: ff, color: amber }]}>Here's a suggested layout.</Text><T>Try it, or set it up yourself.</T>
      {sug.map((b, i) => <T key={i} style={{ color: dim }}>• {ruleText(b)}</T>)}
      <View style={s.row}>
        {sug.length ? <Key label="USE THIS LAYOUT" on onPress={() => { snap(); for (const b of sug) ac.engine.setBinding(sel, b); setSuggest(false); }} /> : null}
        <Key label="SET IT UP MYSELF" onPress={() => { setSuggest(false); w.begin(null); }} />
      </View></View>);
  } else if (sel) {
    const pre = presetFor(sel);
    if (!ac.engine.store.devices[sel]?.bindings.length) {
      body.push(<View key="nw" style={s.box}><Text style={[s.h3, { fontFamily: ff, color: amber }]}>{sel}</Text>
        <T>{pre ? `This is a ${pre.name}.` : 'New controller found. Set it up?'}</T>
        <View style={s.row}>
          {pre ? <Key label="USE ITS LAYOUT" on onPress={() => { snap(); ac.engine.setProfile(sel, presetProfile(pre)); ac.startOutput(); }} />
               : <Key label="QUICK SETUP" on onPress={() => setScan(true)} />}
          <Key label="MAP A CONTROL" onPress={() => { snap(); setMore(false); w.begin(null); }} />
        </View></View>);
    } else {
      body.push(<View key="bar" style={s.row}>
        <Key label="MAP A CONTROL" on onPress={() => { snap(); setMore(false); setQ(''); ac.engine.identify = false; w.begin(null); }} />
        <Key label="WHAT DOES THIS DO?" on={ac.engine.identify} onPress={() => { ac.engine.identify = !ac.engine.identify; redraw(); }} />
        {undo.current.length ? <Key label="UNDO" onPress={() => { const u = undo.current.pop(); if (u) ac.restore(u); }} /> : null}
      </View>);
      // ★★ 12-11 SLOW WHEEL = FINE (fine-by-speed) — only where this controller TURNS the dial (a button on Tune would not change)
      if (ac.engine.store.devices[sel]?.bindings.some(tunesByTurning)) {
        body.push(<View key="wf" style={s.box}><T style={s.bold}>SLOW WHEEL = FINE</T>
          <View style={s.row}>{FINE_SENS.map((v) => <Key key={v} label={FINE_SENS_LABEL[v]} on={ac.wheelFine === v} onPress={() => { ac.setWheelFine(v); redraw(); }} />)}</View>
          <T style={{ color: dim }}>Turn the tuning wheel slowly {'\u2014'} click {'\u2026'} click {'\u2014'} and it tunes in a tenth of the step (50 Hz on a 500 Hz step); turn it at speed and it steps as usual. HIGH counts more of your turning as slow; OFF never steps fine. For every controller on this device.</T>
        </View>);
      }
    }
    const li = ac.lastInput;
    if (li && li.dev === sel && Date.now() - li.at < 8000) {
      const r = ac.engine.inventory.rowOf(sel, li.src);
      const rules = ac.engine.rulesFor(sel, li.src);
      body.push(<T key="li" style={{ color: green }}>{rules.length ? rules.map(ruleText).join(' · ') : `${r ? nameOf(r) : srcLabel(li.src)} — not mapped`}</T>);
    }
  }
  if (sel && rows.length && !(w.step !== 'move' || w.active)) {
    body.push(<Text key="yc" style={[s.sub, { color: dim, fontFamily: ff }]}>YOUR CONTROLLER</Text>);
    const now = Date.now();
    for (const r of rows) {
      const live = ac.engine.inventory.active(sel, r, now, 400);
      body.push(<NavPress key={'r' + r.src} onPress={() => { snap(); setMore(false); setQ(''); w.begin(null, rowDetected(sel, r, nameOf(r))); }}
                          style={[s.ctlRow, { borderColor: live ? green : pt.ink.keyBorder }]}>
        <View style={[s.led, { backgroundColor: live ? green : '#3a332b' }]} />
        <View style={{ flex: 1 }}>
          <Text style={[s.bold, s.txt, { fontFamily: ff, color: ink }]} numberOfLines={1}>{nameOf(r)}  <Text style={{ color: dim, fontWeight: '400' }}>{TYPE_WORDS[r.type]}{advanced ? ` · ${srcLabel(r.src)}${r.src2 ? ' / ' + srcLabel(r.src2) : ''}` : ''}</Text></Text>
          <Text style={[s.txt, { fontFamily: ff, color: dim }]}>→ {rowTargets(ac.engine, ac.registry, sel, r)}</Text>
        </View>
      </NavPress>);
    }
  }
  // ── ADVANCED ──
  if (sel) {
    body.push(<View key="adv" style={{ marginTop: 12 }}><Key label="ADVANCED" on={advanced} onPress={() => setAdvanced(!advanced)} /></View>);
    if (advanced) {
      const prof = ac.engine.store.devices[sel];
      body.push(<Text key="mt" style={[s.sub, { color: dim, fontFamily: ff }]}>MAP BY TYPE</Text>,
        <View key="mtk" style={s.row}>{(['button', 'encoder', 'slider', 'axis'] as CtlType[]).map((ty) => <Key key={ty} label={TYPE_WORDS[ty]} onPress={() => { snap(); setMore(false); w.begin(ty); }} />)}</View>,
        <Text key="ru" style={[s.sub, { color: dim, fontFamily: ff }]}>RULES</Text>);
      (prof?.bindings ?? []).forEach((b, i) => {
        const rel = (b.enc && b.enc !== 'abs' && b.enc !== 'button') || b.src.startsWith('btn:');
        const tk = ac.registry.known(b.target)?.kind;
        body.push(<View key={'b' + i} style={[s.rule, { borderTopColor: pt.ink.divider }]}>
          <T>{ruleText(b)}</T>
          <View style={s.row}>
            <Key label="DELETE" danger onPress={() => { snap(); ac.engine.removeBinding(sel, b); }} />
            {rel && (tk === 'step' || tk === 'level') ? <>
              <Key label="SPEED −" onPress={() => { b.sens = Math.max(0.25, (b.sens ?? 1) - 0.25); ac.engine.setBinding(sel, b); }} />
              <T style={{ color: dim }}>{(b.sens ?? 1).toFixed(2)}×</T>
              <Key label="SPEED +" onPress={() => { b.sens = Math.min(8, (b.sens ?? 1) + 0.25); ac.engine.setBinding(sel, b); }} />
              <Key label={`ACCELERATION ${Math.round((b.accelAmt ?? 1) * 100)}%`} onPress={() => { const a = b.accelAmt ?? 1; b.accelAmt = a >= 1 ? 0 : Math.min(1, a + 0.25); ac.engine.setBinding(sel, b); }} />
            </> : null}
          </View>
        </View>);
      });
      body.push(<Text key="sl" style={[s.sub, { color: dim, fontFamily: ff }]}>SCREEN AND LIGHTS</Text>,
        <T key="slt" style={{ color: dim }}>Send the frequency, mode and station name to the controller's screen, and its lights to follow. Off unless you switch it on.</T>,
        <View key="slk" style={s.row}><Key label={prof?.outputOn ? 'ON' : 'OFF'} on={!!prof?.outputOn} onPress={() => {
          snap(); const p = ac.engine.profile(sel); p.outputOn = !p.outputOn; if (p.outputOn && !p.output) p.output = VIBESDR_DISPLAY;
          ac.engine.resetFeedback(sel); ac.engine.setProfile(sel, p); ac.startOutput(); }} /></View>,
        <Text key="hd" style={[s.sub, { color: dim, fontFamily: ff }]}>HIDE THE ON-SCREEN CONTROLS</Text>,
        <T key="hdt" style={{ color: dim }}>While this controller tunes and zooms, hide the controls for a clean waterfall. One touch brings them back (that touch does nothing else).</T>,
        <View key="hdk" style={s.row}><Key label={prof?.hideControls ? 'ON' : 'OFF'} on={!!prof?.hideControls} onPress={() => {
          snap(); const p = ac.engine.profile(sel); p.hideControls = !p.hideControls; ac.engine.setProfile(sel, p); }} /></View>,
        <Text key="mc" style={[s.sub, { color: dim, fontFamily: ff }]}>MACROS</Text>,
        <T key="mct" style={{ color: dim }}>One button, a whole set-up ("40 m FT8": band, mode, filter). RECORD, then use the controller's own controls in order; the macro keeps where each one ended.</T>,
        ac.engine.recordingSteps !== null
          ? <View key="mcr" style={s.row}><T>Recording: {ac.engine.recordingSteps} steps</T>
              <Key label="SAVE MACRO" on onPress={() => { snap(); const steps = ac.engine.recordStop(); ac.engine.saveMacro({ id: `m${Date.now().toString(36)}`, name: macName.trim() || `Macro ${ac.engine.store.macros.length + 1}`, steps }); setMacName(''); redraw(); }} />
              <Key label="CANCEL" onPress={() => { ac.engine.recordStop(); redraw(); }} /></View>
          : <View key="mcn" style={s.row}>
              <TextInput value={macName} onChangeText={setMacName} placeholder="Name (e.g. 40 m FT8)" placeholderTextColor={dim} maxLength={40}
                         style={[s.search, { flex: 1, minWidth: 140, color: ink, borderColor: pt.ink.keyBorder, fontFamily: ff }]} />
              <Key label="RECORD" onPress={() => {
                const mode = ac.registry.get('mode'); const i = mode?.get?.() ?? -1; const opt = mode?.options?.()[i];
                const hz = ac.registry.get('freq:set')?.getRaw?.();
                ac.engine.recordStart([...(opt ? [{ target: 'mode', op: 'option' as const, option: opt }] : []), ...(hz ? [{ target: 'freq:set', op: 'raw' as const, raw: hz }] : [])]);
                redraw(); }} /></View>,
        ...ac.engine.store.macros.map((m) => <View key={'m' + m.id} style={s.row}><T>{m.name} — {m.steps.length} steps</T>
          <Key label="RUN" onPress={() => { ac.engine.runMacro(m.id, Date.now()); ac.kick(); }} />
          <Key label="DELETE" danger onPress={() => { snap(); ac.engine.deleteMacro(m.id); }} /></View>),
        <Text key="fl" style={[s.sub, { color: dim, fontFamily: ff }]}>FILES</Text>,
        <View key="flk" style={s.row}>
          <Key label="SHARE THIS CONTROLLER" onPress={() => { void Share.share({ title: `VibeSDR controller: ${sel}`, message: exportProfile(ac.engine.store, sel) }).catch(() => {}); }} />
          <Key label="SHARE ALL" onPress={() => { void Share.share({ title: 'VibeSDR controllers', message: exportAll(ac.engine.store) }).catch(() => {}); }} />
          <Key label="IMPORT…" onPress={() => { void (async () => {
            try {
              const res = await DocumentPicker.getDocumentAsync({ type: '*/*', copyToCacheDirectory: true });
              if (res.canceled || !res.assets?.length) return;
              const r = importJson(await FileSystem.readAsStringAsync(res.assets[0].uri));
              if (!r) { setMsg('That file is not a VibeSDR controller profile.'); return; }
              snap();
              if (r.kind === 'all') ac.restore(JSON.stringify({ kind: 'vibesdr-controllers', ...r.store }));
              else { ac.engine.setProfile(sel, r.profile); for (const m of r.macros) ac.engine.saveMacro(m); }
              ac.startOutput(); setMsg('Imported.');
            } catch { setMsg('Could not read that file.'); }
          })(); }} />
        </View>,
        ...(msg ? [<T key="msg" style={{ color: green }}>{msg}</T>] : []),
        <Text key="pr" style={[s.sub, { color: dim, fontFamily: ff }]}>PRESETS</Text>,
        <View key="prk" style={s.row}>{PRESETS.map((p) => <Key key={p.id} label={p.name} onPress={() => { snap(); ac.engine.setProfile(sel, presetProfile(p)); ac.startOutput(); }} />)}</View>,
        <View key="rs" style={s.row}><Key label="SCAN CONTROLS" onPress={() => setScan(true)} /><Key label="SUGGEST A LAYOUT" onPress={() => setSuggest(true)} />
          <Key label="START AGAIN" danger onPress={() => { snap(); ac.engine.setProfile(sel, { bindings: [] }); }} /></View>);
    }
  }
  body.push(<Text key="help" style={[s.help, { color: dim, fontFamily: ff, borderTopColor: pt.ink.divider }]}>
    Built your own controller? Send us a MIDI monitor dump of every control — both directions — and what its screen accepts, and we will add it as a preset.</Text>);

  return (
    <CcCtx.Provider value={cc}><NavCtx.Provider value={navCtx}>
    <Modal visible transparent animationType="fade" onRequestClose={close}
           supportedOrientations={['portrait', 'landscape', 'landscape-left', 'landscape-right']}>
      <PopupScrim style={s.backdrop} color="rgba(0,0,0,0.6)" onPress={close} onTouchStart={noteTouchInteraction} />
      <View pointerEvents="box-none" style={[s.frame, {
        paddingTop: Math.max(insets.top, 12) + 4, paddingBottom: Math.max(insets.bottom, 12) + 4,
        paddingLeft: Math.max(insets.left, 12), paddingRight: Math.max(insets.right, 12) }]}>
        <View style={[s.card, { borderColor: pt.ink.border }, surf.opaque && !pt.metal && { backgroundColor: surf.fill(CARD_BG) }, metalFrame]}
              onTouchStart={noteTouchInteraction}>
          <PopupPlate radius={16} />
          <View style={s.head}>
            <Text style={[s.title, { fontFamily: ff }]}>CONTROLLERS</Text>
            <Key label="CLOSE" onPress={close} />
          </View>
          <PopupWindow style={s.bodyWrap} metalStyle={s.bodyWin}>
            <ScrollView {...scrollProps} style={s.body} contentContainerStyle={[s.bodyIn, scrollLane]} keyboardShouldPersistTaps="handled">{body}</ScrollView>
          </PopupWindow>
        </View>
      </View>
    </Modal>
    </NavCtx.Provider></CcCtx.Provider>
  );
}

/** A row tapped in the list: the wizard already knows the control (no "move it" step). */
function rowDetected(dev: string, r: ControlRow, words: string): Detected {
  return { dev, src: r.src, src2: r.src2, type: r.type, words,
           enc: r.enc ?? (r.type === 'updown' ? (r.src2 ? 'incdec' : 'pulse') : r.type === 'slider' ? 'abs' : undefined) };
}

const makeS = (pt: PopupTokens) => StyleSheet.create({
  backdrop: { position: 'absolute', left: 0, right: 0, top: 0, bottom: 0 },
  frame: { position: 'absolute', left: 0, right: 0, top: 0, bottom: 0, alignItems: 'center' },
  card: { flex: 1, width: '100%', maxWidth: 760, backgroundColor: CARD_BG, borderWidth: 1, borderRadius: 12, overflow: 'hidden' },
  head: {
    flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', gap: 10, paddingHorizontal: 14, paddingVertical: 10,
    ...(pt.metal ? { borderBottomWidth: 0 } : { borderBottomWidth: 1, borderBottomColor: pt.ink.divider }),
  },
  title: onMetal(pt, { color: pt.ink.text, fontSize: 13, letterSpacing: 3, fontWeight: '700' }, engraveText(pt)),
  bodyWrap: { flex: 1 },
  bodyWin: { marginHorizontal: 10 },
  body: { flex: 1, paddingHorizontal: 14 },
  bodyIn: { paddingVertical: 12, gap: 8 },
  txt: { fontSize: 13, lineHeight: 19 },
  bold: { fontWeight: '700' },
  step: { fontSize: 16, fontWeight: '700' },
  h3: { fontSize: 15, fontWeight: '700', letterSpacing: 1 },
  h4: { fontSize: 11, letterSpacing: 1.5, marginTop: 6 },
  sub: { fontSize: 11, letterSpacing: 2, marginTop: 12 },
  box: { borderWidth: 1, borderColor: pt.ink.keyBorder, borderRadius: 10, padding: 10, gap: 8 },
  row: { flexDirection: 'row', flexWrap: 'wrap', gap: 6, alignItems: 'center' },
  key: { borderWidth: 1, borderRadius: 8, paddingVertical: 7, paddingHorizontal: 12 },
  keyTxt: { fontSize: 12, fontWeight: '700', letterSpacing: 0.8 },
  keyMetal: { minWidth: 90 },
  search: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 10, paddingVertical: 8, fontSize: 14 },
  ctlRow: { flexDirection: 'row', alignItems: 'center', gap: 10, borderWidth: 1, borderRadius: 8, paddingVertical: 6, paddingHorizontal: 10 },
  led: { width: 10, height: 10, borderRadius: 5 },
  rule: { borderTopWidth: StyleSheet.hairlineWidth, paddingTop: 6, gap: 4 },
  help: { fontSize: 11, lineHeight: 16, marginTop: 14, paddingTop: 8, borderTopWidth: StyleSheet.hairlineWidth },
});
