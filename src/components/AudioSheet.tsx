import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useAmSyncShown } from '../services/amSyncStore';
import { amSyncReadout } from '../services/amSync';
import { NATIVE_METERS } from './nativeMetersOn';
import { useNativeMeterValues } from '../hooks/useNativeMeterValues';
import { RECORD_BUFFER_CHOICES, type RecordBufferSeconds } from '../services/recordBuffer';
import {
  Modal, PanResponder, ScrollView, StyleSheet, Text, TextInput, TouchableOpacity, View, useWindowDimensions, Animated,
  NativeModules, Platform, UIManager, requireNativeComponent,
} from 'react-native';
import { SHAPING_PRESETS } from '../generated/shapingPresets';
import {
  MODE_GROUPS, SHAPING_FLAT, USER_PRESETS_MAX, assignEq, currentGroup, presetBands, presetName, readShaping, shapingSummary,
  subscribeShaping, writeShaping,
  type ShapingCfg, type UserPreset,
} from '../services/shapingStore';
import { hexToRgbStr } from '../utils/tefLook';
import { RotateSheet, SheetRise, useRisingPressRetention } from './RotateFade';
import Slider from '@react-native-community/slider';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { useTheme } from '../contexts/ThemeContext';
import type { DspFilterDesc, DspParamDesc } from './MenuSheet';
import { NavCtx, NavRow, NavSlot, RowCtx, usePanelNav, useNavButton, useNavRange, noteTouchInteraction, useNavFocus, NAV_ADJUST } from './PanelNav';
import SectionIcon, { type SectionIconName } from './SectionIcon';
import { meterText, useMeters, type MeterBus } from './ControlsBar';
import { isKiwiProtocol } from '../services/sdrTypes';
import { balanceGains } from '../services/dualMix';
import {
  usePopupStyles, usePopupTheme, usePopupSurface, usePopupFrame, onMetal, engraveText,
  PopupKey, PopupFader, PopupPlate, PopupHandle, useSheetDrag, sheetCap, PopupScrim, PopupWindow, type PopupTokens,
  scrollLane, scrollLaneOutset,
} from './PopupShell';
import { sMeterText, sqlClosedOf } from '../constants/meters';
import { setMacAudioVolume, toggleMacAudioMute, useMacAudio } from '../services/macAudio';
import { macVolumeLabel } from '../constants/macAudio';
import { PAGING_REC_SILENT, PAGING_REC_NOTE } from '../services/paging';
import { useReduceMotion } from '../hooks/useReduceMotion';   // ★ V12 PAGE: REC is silent while it runs
import { BINAURAL_AM_HELP, BINAURAL_IQ_HELP } from '../services/binauralModes';   // ★★ b101 Binaural AM / I/Q

// Local copy of the menu's accessibility palette so this sheet is self-contained
// (no shared-internals refactor of MenuSheet). Values mirror MenuSheet's `C`.
/** The sheet's own glass — see usePopupSurface for what Transparency OFF does with it. (No dim behind the sheet since
 *  2026-10-04 — see the PopupScrim below.) */
const SHEET_BG = 'rgba(8,6,1,0.97)';
/** The squelch fader's index line while the gate MUTES (§4.3's closed-ring red). */
const SQL_MUTING = '#ff3a2e';

/** Silver / black keep the literals the sheet drew (those keys and labels draw through `onMetal` and PopupKey). */
const C_METAL = {
  muted:       'rgba(255,255,255,0.92)',
  track:       'rgba(255,255,255,0.92)',
  btnBg:       'rgba(20,18,14,0.85)',
  border:      'rgba(255,255,255,0.30)',
  active:      'rgba(255,200,0,0.12)',
  divider:     'rgba(255,255,255,0.12)',
  sectionC:    'rgba(180,190,210,0.80)',
};
const audioCache = new WeakMap<PopupTokens, typeof C_METAL>();
/**
 * ★★ The sheet's own palette, from the LIVE tokens (Stuart, 2026-10-12: "yes colours apply everywhere including
 * directory if possible"). On the default chassis: key legends, key borders, the selected fill and a slider's empty
 * track in the CONTROLS colour; section labels and rules in the TEXT colour (popupTokens ink). `track` is its own
 * role: the fill is the controls colour too, so the empty track is the same hue held well back (the key border's
 * .35), or a slider would read as full. Cached per token object, so every caller shares one (NavSlider compares it).
 */
function audioC(pt: PopupTokens): typeof C_METAL {
  if (pt.metal) return C_METAL;
  let c = audioCache.get(pt);
  if (!c) {
    c = { muted: pt.ink.key, track: pt.ink.keyBorder, btnBg: C_METAL.btnBg, border: pt.ink.keyBorder,
          active: pt.ink.keyBgAct, divider: pt.ink.divider, sectionC: pt.ink.section };
    audioCache.set(pt, c);
  }
  return c;
}

/**
 * The squelch control: the LIVE SIGNAL METER IS the control. Signal fills the bar, a needle with a
 * grabbable ball marks the threshold, and the fill reddens while the gate is muting you.
 *
 * There used to be a slider and a number above this. Both are gone deliberately:
 *  - the slider was a second, static bar with its own ball, sitting directly above a live one — two
 *    bars, two balls, and only one of them meant anything;
 *  - the number ("≥27") was unreadable in the sense that matters: 27 of what, relative to a noise
 *    floor you can't see? You set squelch by pointing at noise, not by naming a figure.
 * What is left is the one gesture that was always the real interaction: drag the ball to just above
 * the noise. Drag it off the left end to turn squelch off.
 *
 * THE NEEDLE IS ALWAYS DRAWN, including when squelch is OFF — parked at the left end and dimmed.
 * A handle that only appears once the thing is already on is a handle you can never use to turn it
 * on, which is exactly how v2 shipped: with squelch off there was simply nothing to grab.
 *
 * `level` and `pos` are the meter bus's own 0..1 bar scale — the same numbers the main signal meter
 * draws, so this needle sits exactly where that red line sits. `pos` < 0 = squelch off.
 * `onDrag` receives a 0..1 position, or -1 for off; SDRScreen converts to the backend's native unit.
 */
// ── Keyboard-reachable slider (see PanelNav; same shape as MenuSheet's) ──────
function NavSlider(props: React.ComponentProps<typeof Slider>) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  const { minimumValue = 0, maximumValue = 1, step, value = 0, onValueChange } = props;
  const nudge = step && step > 0 ? step : (maximumValue - minimumValue) / 20;
  // ★ ATTACH THE REF. Without it reveal cannot measure the slider and falls back to the old
  // row-height ESTIMATE, which is why a slider landed barely in view at the foot of the sheet
  // while every button centred correctly — the buttons attach theirs and the sliders did not.
  const { focused, adjusting, viewRef } = useNavRange((dir) => {
    const next = Math.max(minimumValue, Math.min(maximumValue, value + dir * nudge));
    if (next !== value) onValueChange?.(next);
  });
  const pt = usePopupTheme();
  const C = audioC(pt);
  if (pt.metal) {
    // ★ §10.3: a slide fader; unlit exactly where the slider's track went muted ("Off").
    return (
      <PopupFader innerRef={viewRef as any} value={value} minimumValue={minimumValue} maximumValue={maximumValue}
        step={step} onValueChange={onValueChange} onSlidingComplete={props.onSlidingComplete}
        active={props.minimumTrackTintColor !== C.track} focused={focused} adjusting={adjusting}
        style={[StyleSheet.flatten(props.style) as any, { height: 24 }]} />
    );
  }
  return (
    <Slider ref={viewRef as any} {...props}
      minimumTrackTintColor={focused ? (adjusting ? NAV_ADJUST : focusC.ring) : props.minimumTrackTintColor}
      thumbTintColor={focused ? (adjusting ? NAV_ADJUST : focusC.ring) : props.thumbTintColor} />
  );
}

export function SquelchBar({ level, raw, pos, gate, auto = false, onDrag, onDragEnd }: {
  level: number; pos: number; gate?: boolean;
  /** The meter's RAW level (MeterValues.raw, before smoothing) — the silver / black fader draws the
   *  live signal from it. Absent on a backend without one → `level`. */
  raw?: number;
  /** Auto squelch is driving the threshold: the bar fades but stays visible, the ball becomes a red
   *  line that moves on its own, and the bar says so. It stays DRAGGABLE — the drag is how you take
   *  it back (SDRScreen switches auto off on the first touch). */
  auto?: boolean;
  /** ★ A NORMALISED value: 0..1 along the bar, or -1 for off. NOT a coordinate — the
   *  parameter was called `x` and that misreading cost a real bug (see the nav note below). */
  onDrag?: (v: number) => void;
  onDragEnd?: () => void;
}) {
  const st = usePopupStyles(makeSt);
  const pt = usePopupTheme();
  // The bar's position in WINDOW coordinates, measured on layout.
  //
  // ★ Do NOT use the touch's locationX. It is relative to whichever view actually received the
  // touch, and once the ball slides under your finger that view becomes the BALL — so locationX
  // collapses to 0..22 and the needle lurches back towards the left. That is what "not latching to
  // my finger" and the "ghost of a 2nd needle" both were: one value fighting another every frame.
  // pageX minus a measured origin is target-independent and cannot do that.
  const bar = useRef<View>(null);
  const geo = useRef({ x: 0, w: 1 });
  const measure = useCallback(() => {
    bar.current?.measureInWindow((x, _y, width) => { geo.current = { x, w: Math.max(1, width) }; });
  }, []);

  // `held` is the value THIS control owns while the user is interacting. It stays put after release
  // instead of reverting to `pos`: the gate value goes out to the backend and comes back through the
  // meter bus, and until that round-trip completes (or if it never confirms, as on a backend whose
  // line position we can't derive) reverting means the ball visibly snaps back out from under the
  // finger that just placed it. Cleared only once `pos` agrees, so external changes still win.
  const [held, setHeld] = useState<number | null>(null);
  useEffect(() => {
    if (held === null) return;
    if (Math.abs(pos - held) < 0.02 || (held < 0 && pos < 0)) setHeld(null);
  }, [pos, held]);

  /* ★ A leftover `held` must not survive the switch INTO auto: it is this control's memory of a
   *   finger, and under auto the threshold is no longer the finger's. Without this the red line
   *   would sit at wherever it was last dragged until the round-trip test happened to agree. */
  useEffect(() => { if (auto) setHeld(null); }, [auto]);

  const shown = auto ? pos : (held ?? pos);
  const off = shown < 0;
  // Red = the gate is REALLY muting. Prefer its own verdict over bar geometry; while dragging,
  // geometry is all we have (the new threshold hasn't round-tripped yet).
  const closed = !off && (held !== null ? level < shown : (gate ?? (level < shown)));
  // Parked at the left end when off — the handle stays on screen and in reach.
  const handleX = `${Math.max(0, Math.min(1, off ? 0 : shown)) * 100}%` as const;

  const apply = useCallback((pageX: number) => {
    const { x, w } = geo.current;
    const raw = (pageX - x) / w;
    // Dragging off the LEFT edge is how you turn it off — the same gesture as "no threshold at
    // all", rather than a separate control to hunt for.
    const v = raw < -0.04 ? -1 : Math.max(0, Math.min(1, raw));
    setHeld(v); onDrag?.(v);
  }, [onDrag]);

  // ★★ Keyboard / D-pad adjustment, in VALUES — not coordinates.
  //
  // The first attempt synthesised a fake pageX and pushed it through onDrag. That was
  // wrong twice over: `onDrag` is TYPED `(x: number)` but `apply` actually hands it the
  // NORMALISED value, so once the bar had been measured it received something like 182
  // where 0..1 was expected — clamped to maximum, squelching everything, with every later
  // press recomputing from that. Stuart: "it jumped to the right edge, squelched everything
  // and then I couldn't get back out." A misleading parameter name, believed rather than
  // checked against the one line that calls it.
  //
  // ★ LEFT AT ZERO TURNS IT OFF, mirroring the drag gesture (drag off the left edge = off).
  // Without it there is no keyboard way back out of a squelch you have just applied.
  const { focused: navFocused, adjusting: navAdjusting, viewRef: navViewRef } = useNavRange((dir) => {
    const cur = held ?? pos;
    if (dir < 0 && cur >= 0 && cur <= 0.001) { setHeld(-1); onDrag?.(-1); onDragEnd?.(); return; }
    const base = cur < 0 ? 0 : cur;
    const next = Math.max(0, Math.min(1, base + dir * 0.04));
    setHeld(next); onDrag?.(next); onDragEnd?.();
  });

  const pan = useMemo(() => PanResponder.create({
    // CAPTURE phase, not bubble. The sheet is inside a ScrollView, and a ScrollView claims a touch
    // the moment it moves more than a few pixels — so a drag that starts with any vertical
    // component gets stolen before the bubble-phase handlers are ever asked. Capturing is the
    // difference between "very difficult to get it latching" and grabbing it first time.
    onStartShouldSetPanResponderCapture: () => !!onDrag,
    onMoveShouldSetPanResponderCapture: () => !!onDrag,
    // And once claimed, never give it back mid-drag.
    onPanResponderTerminationRequest: () => false,
    onShouldBlockNativeResponder: () => true,
    onPanResponderGrant: (e) => { measure(); apply(e.nativeEvent.pageX); },
    onPanResponderMove: (e) => apply(e.nativeEvent.pageX),
    // Tell the owner the gesture is over so it can unfreeze the noise floor (see onSquelchDrag).
    onPanResponderRelease: () => onDragEnd?.(),
    onPanResponderTerminate: () => onDragEnd?.(),
  }), [onDrag, onDragEnd, apply, measure]);

  if (pt.metal) {
    // ★★ SILVER / BLACK: THE SAME CONTROL AS A SLIDE FADER (§10.3). Same gesture, same geometry
    //   (0..1 across the full width, off the left end = off), same keyboard nudge — only the drawing
    //   changes: a recessed slot; the live signal behind the fill at white α .22 (the RAW level, the
    //   one the analogue needle springs from, §4.5); the fill in the controls colour up to the
    //   threshold; a brushed cap whose index line is the controls colour while the gate is OPEN and
    //   red while it MUTES — decided by sqlClosedOf(), the one rule the deck's meters read.
    //   Under AUTO the cap goes (it is not yours to hold) and a red line marks the threshold, as today.
    const f = pt.fader;
    const x = Math.max(0, Math.min(1, off ? 0 : shown));
    const lvl = Math.max(0, Math.min(1, raw ?? level));
    const muting = held !== null ? (!off && level < shown) : sqlClosedOf(shown, gate, level);
    return (
      <View ref={(r: any) => { (bar as any).current = r; (navViewRef as any).current = r; }}
            style={[st.sqlBarWrap, navFocused && st.sqlBarFocused, navAdjusting && { borderColor: NAV_ADJUST }, auto && st.sqlBarAuto]}
            {...(onDrag ? pan.panHandlers : {})}
            hitSlop={{ top: 14, bottom: 14, left: 10, right: 10 }}
            onLayout={measure}>
        {auto && <Text pointerEvents="none" style={st.sqlAutoOverlayTxt}>AUTO SQUELCH ACTIVE</Text>}
        <View pointerEvents="none" style={st.fBox}>
          <View style={[st.fSlot, { backgroundColor: f.slot }]} />
          <View style={[st.fSlotLip, { backgroundColor: f.slotLip }]} />
          <View style={[st.fFill, { width: `${lvl * 100}%`, backgroundColor: f.level }]} />
          {!off && (
            <View style={[st.fFill, { width: `${x * 100}%`, backgroundColor: f.fill, shadowColor: f.fillGlow }]} />
          )}
          {auto ? (
            <View style={[st.fAutoLine, { left: `${x * 100}%` }]} />
          ) : (
            <View style={[st.fCap, { left: `${x * 100}%`, borderColor: f.capBorder, backgroundColor: f.capColors[1] }]}>
              <View style={[st.fCapTop, { backgroundColor: f.capColors[0] }]} />
              <View style={[st.fCapBot, { backgroundColor: f.capColors[2] }]} />
              <View style={[st.fCapHi, { backgroundColor: f.capHi }]} />
              <View style={[st.fCapLine, off
                ? { backgroundColor: pt.legend }
                : { backgroundColor: muting ? SQL_MUTING : f.lineColor, shadowColor: muting ? SQL_MUTING : f.lineGlow }]} />
            </View>
          )}
        </View>
      </View>
    );
  }

  return (
    <View ref={(r: any) => { (bar as any).current = r; (navViewRef as any).current = r; }}
          // ★ FADES BUT STAYS VISIBLE (and stays draggable): the live signal is still the thing worth
          //   watching while auto is on, and a bar that vanished would take the evidence with it.
          style={[st.sqlBarWrap, navFocused && st.sqlBarFocused, navAdjusting && { borderColor: NAV_ADJUST }, auto && st.sqlBarAuto]}
          {...(onDrag ? pan.panHandlers : {})}
          hitSlop={{ top: 14, bottom: 14, left: 10, right: 10 }}
          onLayout={measure}>
      <View style={st.sqlBarTrack}>
        <View style={[st.sqlBarFill, {
          width: `${Math.max(0, Math.min(1, level)) * 100}%`,
          backgroundColor: closed ? 'rgba(255,77,77,0.9)' : 'rgba(255,255,255,0.9)',
        }]} />
      </View>
      {/* pointerEvents none: the handles must never become the touch target — see the note above. */}
      {/* ★★ UNDER AUTO THE BALL BECOMES A RED LINE. The ball is a HANDLE and the threshold is no
             longer yours to hold: a grabbable-looking ball moving by itself invites a fight with the
             tracker. The line is the same indicator the main signal meter draws, and it is drawn from
             the SETTING, not from the momentarily-applied threshold — during the hang the applied
             value is at the bottom of the scale, so a line drawn from it would slam to the far left
             every time somebody spoke (see the tick in SDRScreen). */}
      <View pointerEvents="none" style={[st.sqlNeedle, { left: handleX },
                    auto && st.sqlNeedleAuto,
                    off && !auto && { backgroundColor: 'rgba(255,255,255,0.35)' }]} />
      {!auto && (
        <View pointerEvents="none" style={[st.sqlBall, { left: handleX },
                      off && { backgroundColor: 'rgba(255,255,255,0.35)' }]} />
      )}
      {auto && (
        <View pointerEvents="none" style={st.sqlAutoOverlay}>
          <Text style={st.sqlAutoOverlayTxt}>AUTO SQUELCH ACTIVE</Text>
        </View>
      )}
    </View>
  );
}

/* ── The whole squelch control: the live bar, its hint, and auto squelch ─────────────────────────
 * ★★ ONE COMPONENT FOR ALL THREE BACKENDS' BARS (local/VibeServer, Kiwi, SNR). They were three
 *    copies of the same JSX, which was survivable while it was a bar and a sentence; adding a
 *    toggle, a slider and a disabled-reason to each copy is how two of them come to disagree about
 *    where a control is or what it says. The backend difference is in the CONDITION that draws it,
 *    which stays where it was.                                                                    */
function SquelchControl({
  level, raw, pos, gate, onDrag, onDragEnd, auto, onAuto, margin, onMargin, autoOk,
}: {
  level: number; raw?: number; pos: number; gate?: boolean;
  onDrag?: (v: number) => void; onDragEnd?: () => void;
  auto: boolean; onAuto?: (on: boolean) => void;
  margin: number; onMargin?: (db: number) => void;
  autoOk: boolean;
}) {
  const st = usePopupStyles(makeSt);
  const pt = usePopupTheme();
  const C = audioC(pt);
  return (
    <View style={{ flex: 1 }}>
      <SquelchBar level={level} raw={raw} pos={pos} gate={gate} auto={auto}
                  onDrag={onDrag} onDragEnd={onDragEnd} />
      <Text style={st.sqlHint}>
        {auto
          /* ★ Under auto the old sentence would be a lie — the threshold is MEANT to move. So the
           *   hint changes to say what the movement is, and to say where the way out is: a drag.
           *   Stuart: "People love it so we need to get it right but I avoid it because I cannot get
           *   it right myself." Someone who cannot set it by hand needs to be told it is working. */
          ? 'The threshold tracks this channel\'s own quiet level and sits the chosen amount above it. Drag the bar to take over by hand.'
          : 'Your squelch stays at the signal level you set. The needle drifts a little here and on the live meter as the noise floor moves — that\'s normal, not the setting changing.'}
      </Text>
      {onAuto && (
        <NavRow>
          <View style={st.sqlAutoRow}>
            <Btn label="AUTO SQUELCH" active={auto}
                 onPress={autoOk ? () => onAuto(!auto) : undefined}
                 style={autoOk ? undefined : { opacity: 0.4 }} />
            {/* ★★ THE REASON, NOT JUST A GREY BUTTON. A toggle that cannot work must say why it
                   cannot, or the listener concludes the FEATURE is broken rather than unavailable
                   here — and the accessibility hint carries the same sentence for a reader who
                   never sees the grey. */}
            {!autoOk && (
              <Text style={st.sqlAutoWhy}
                    accessibilityHint="Auto squelch needs a channel signal reading this receiver does not send.">
                Needs a channel signal reading this receiver does not send.
              </Text>
            )}
          </View>
        </NavRow>
      )}
      {/* ★ SHOWN ONLY WHILE AUTO IS ON: off, it sets nothing. "ABOVE NOISE" rather than "margin" —
             margin is what the code and OpenWebRX call it and it means nothing to a listener. */}
      {onAuto && auto && (
        <NavRow>
          <View style={st.sqlAutoMarginRow}>
            <Text style={st.sqlAutoMarginCap}>ABOVE NOISE</Text>
            <NavSlider style={st.bwSlider}
              minimumValue={4} maximumValue={20} step={1}
              value={Math.max(4, Math.min(20, margin))}
              onValueChange={(v: number) => onMargin?.(v)}
              minimumTrackTintColor={pt.gold.fill}
              maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
            <Text style={st.bwVal}>{`+${Math.round(margin)} dB`}</Text>
          </View>
        </NavRow>
      )}
    </View>
  );
}

/* ── ★★ V12 VFO A/B round 3: one VFO's squelch-row label — SQUELCH, the VFO's letter in its needle colour, and its MUTE.
 *  A muted VFO keeps decoding and its meter keeps moving; the other comes to the middle, both ears (the server's mix). */
/** ★★★ beta93 the VFO A / VFO B tag on an NR / AUTO NOTCH / NOISE BLANKER row, in that VFO's needle colour. */
function VfoDspTag({ vfo, colour }: { vfo: 'A' | 'B'; colour: string }) {
  const st = usePopupStyles(makeSt);
  return <Text style={[st.bwLabel, { color: colour, fontWeight: '700', width: undefined, marginLeft: 4 }]}
               accessibilityLabel={`VFO ${vfo}`}>{vfo}</Text>;
}

function VfoSqlLabel({ vfo, colour, muted, onMute, dec }: { vfo: 'A' | 'B'; colour: string; muted: boolean; onMute: (on: boolean) => void; dec?: boolean }) {
  const st = usePopupStyles(makeSt);
  return (
    <View style={[st.sqlLabel, { alignItems: 'flex-start' }]}>
      <Text style={st.bwLabel}>SQUELCH</Text>
      {/* ★★ DEC: this VFO is decoding (decode on either VFO, 2026-10-27) — the needle's label says the same */}
      <Text style={[st.bwLabel, { color: colour, fontWeight: '700' }]}
            accessibilityLabel={dec ? `VFO ${vfo}, decoding` : `VFO ${vfo}`}>{dec ? `VFO ${vfo} · DEC` : `VFO ${vfo}`}</Text>
      <Btn label={muted ? 'MUTED' : 'MUTE'} active={muted} onPress={() => onMute(!muted)}
           style={{ minWidth: 0, paddingHorizontal: 6, marginTop: 4 }} />
    </View>
  );
}

/** ★★★ THE A ⟷ B BALANCE ROW (Stuart, 2026-10-30: "we need a way to balance the A/B on the same server in the same way
 *  as we do the dual server audio to compensate for a louder broadcast station and an SSB contact … simply put it in the
 *  audio menu next to the squelch controls for both VFO's"). The two-server balance's rule (dualMix.ts balanceGains),
 *  applied by the server: the middle is both at their own level; slide towards a VFO and the OTHER is turned down —
 *  nothing is ever turned up; all the way = that VFO alone, in both ears. Stereo, VFO STEREO off and mono alike.
 *  ★ Keyboard / controller: the slider is a value stop as every slider in this sheet is (PanelNav's one scheme: Enter
 *    to adjust, left / right a tenth at a time, Enter or Back to finish); EVEN beside it centres in one press. */
function VfoBalanceRow({ balance, onBalance, colourA, colourB }: {
  balance: number; onBalance: (b: number) => void; colourA: string; colourB: string;
}) {
  const st = usePopupStyles(makeSt);
  const pt = usePopupTheme();
  const C = audioC(pt);
  const bg = balanceGains(balance), g = { a: bg.s1, b: bg.s2 };   // ★ the two-server rule: s1 = A, s2 = B
  const db = (x: number) => `${Math.round(20 * Math.log10(x))} dB`;
  const val = g.a === 1 && g.b === 1 ? 'EVEN' : g.a === 0 ? 'B only' : g.b === 0 ? 'A only'
            : g.a < 1 ? `A ${db(g.a)}` : `B ${db(g.b)}`;
  return (
    <View style={st.bwRow}>
      <View style={[st.sqlLabel, { alignItems: 'flex-start' }]}>
        <Text style={st.bwLabel}>BALANCE</Text>
        <Btn label="EVEN" active={false} pip={false} onPress={() => onBalance(0)}
             style={{ minWidth: 0, paddingHorizontal: 6, marginTop: 4 }} />
      </View>
      <Text style={[st.bwLabel, { color: colourA, fontWeight: '700', width: 14, textAlign: 'center' }]}
            accessibilityLabel="VFO A">A</Text>
      <NavSlider style={st.bwSlider}
        minimumValue={-1} maximumValue={1}
        value={balance}
        onValueChange={(v: number) => onBalance(v)}
        accessibilityLabel={`VFO A B balance, ${val}`}
        minimumTrackTintColor={g.a < 1 || g.b < 1 ? pt.gold.fill : C.track}
        maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
      <Text style={[st.bwLabel, { color: colourB, fontWeight: '700', width: 14, textAlign: 'center' }]}
            accessibilityLabel="VFO B">B</Text>
      <Text style={st.bwVal}>{val}</Text>
    </View>
  );
}

// ── Helpers (local copies) ────────────────────────────────────────────────────
function fmtRecTime(s: number) {
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
  return `${h}:${String(m).padStart(2, '0')}:${String(sec).padStart(2, '0')}`;
}
function fmtParamName(n: string) { return n.replace(/_/g, ' ').toUpperCase(); }
function dspStep(min: number, max: number) {
  const r = max - min;
  if (r <= 1)   return 0.01;
  if (r <= 10)  return 0.1;
  if (r <= 100) return 1;
  return Math.pow(10, Math.floor(Math.log10(r)) - 2);
}
function fmtDspVal(v: number, step: number) {
  return v.toFixed(step < 0.1 ? 2 : step < 1 ? 1 : 0);
}

// ── Small primitives (local copies of MenuSheet's) ───────────────────────────
function SectionLabel({ label, icon }: { label: string; icon?: SectionIconName }) {
  const st = usePopupStyles(makeSt);
  const pt = usePopupTheme();
  const C = audioC(pt);
  return (
    <View style={st.sectionBar}>
      <View style={st.sectionRow}>
        {icon && <SectionIcon name={icon} size={16} color={pt.metal ? pt.label : C.sectionC} />}
        <Text style={st.sectionLabel}>{label}</Text>
      </View>
    </View>
  );
}
/** ★★★ One VFO's recording clock — ticks itself once a second (never the whole sheet). */
function VfoRecClock({ label, startedAt, st }: { label: string; startedAt: number; st: any }) {
  const [now, setNow] = React.useState(Date.now());
  React.useEffect(() => { const t = setInterval(() => setNow(Date.now()), 1000); return () => clearInterval(t); }, []);
  return (
    <PopupWindow style={st.recTimer} metalStyle={st.recTimerWin}>
      <View style={st.recDot} />
      <Text style={st.recTime}>{label} {fmtRecTime(Math.max(0, Math.floor((now - startedAt) / 1000)))}</Text>
    </PopupWindow>
  );
}

function BtnRow({ children, end }: { children: React.ReactNode; end?: boolean }) {
  const st = usePopupStyles(makeSt);
  return <NavRow><View style={[st.btnRow, end && st.btnRowEnd]}>{children}</View></NavRow>;
}
function Btn({ label, active, onPress, full, style, pip }: {
  label: string; active?: boolean; onPress?: () => void; full?: boolean; style?: object;
  /** Silver / black: the LED pip. Defaults to "has an on/off state" (`active` given). */
  pip?: boolean;
}) {
  const st = usePopupStyles(makeSt);
  const pt = usePopupTheme();
  const { focused, viewRef } = useNavButton(onPress);
  const retain = useRisingPressRetention();   // ★ a press while the sheet rises (RotateFade SheetRisingCtx)
  if (pt.metal) {
    return (
      <PopupKey ref={viewRef as any} label={label} active={!!active} pip={pip ?? active !== undefined}
        onPress={onPress} disabled={!onPress} focused={focused} height={34} fontSize={12}
        // ★ A disabled key dims ONCE (PopupKey's own .45) — the caller's opacity would stack on it.
        style={[{ minWidth: 72 }, full && st.btnFull, style && { ...StyleSheet.flatten(style as any), opacity: undefined }]} />
    );
  }
  return (
    <TouchableOpacity
      ref={viewRef as any}
      style={[st.btn, active && st.btnActive, full && st.btnFull, style,
              focused && st.btnFocused]}
      onPress={onPress} hitSlop={4} activeOpacity={0.7} pressRetentionOffset={retain}
    >
      <Text style={[st.btnText, active && st.btnTextActive]}>{label}</Text>
    </TouchableOpacity>
  );
}
function SubLabel({ label }: { label: string }) {
  const st = usePopupStyles(makeSt);
  return <Text style={st.subLabel}>{label}</Text>;
}
function SegBtn({ label, active, onPress }: { label: string; active: boolean; onPress: () => void }) {
  const st = usePopupStyles(makeSt);
  const pt = usePopupTheme();
  const { focused, viewRef } = useNavButton(onPress);
  const retain = useRisingPressRetention();
  if (pt.metal) {
    return <PopupKey ref={viewRef as any} label={label} active={active} pip onPress={onPress}
                     focused={focused} height={32} fontSize={11} style={{ minWidth: 54 }} />;
  }
  return (
    <TouchableOpacity ref={viewRef as any}
      style={[st.btn, active && st.btnActive, focused && st.btnFocused]}
      onPress={onPress} hitSlop={4} activeOpacity={0.7} pressRetentionOffset={retain}>
      <Text style={[st.btnText, active && st.btnTextActive]}>{label}</Text>
    </TouchableOpacity>
  );
}

/**
 * One of the sheet's small ON / OFF (or pick-one) keys — AUTO NOTCH, NOISE BLANKER, NFM AUDIO,
 * UNCOMP, RAW IQ, DE-EMPH, WFM STEREO, the broadcast-FM row. Default chassis: today's pill, drawn
 * exactly as it was inline (gold fill when on, black legend). Silver / black: a dome key with its
 * LED pip (§10.3 — the pip replaces every gold fill).
 */
type ToggleProps = {
  label: string; on: boolean; onPress: () => void;
  /** Today's horizontal padding (16 for a lone switch, 10 / 9 in a row of choices). */
  padH?: number; marginLeft?: number; a11y?: string;
};
/**
 * ★★ REGISTERS ITSELF (controller audit group C, 2026-10-20): every Toggle was skipped by the pad — MUTE, the record
 *   buffer, notch, binaural, NBX, VOICE/RAW, raw audio, IQ OUT, de-emphasis, stereo, the FM row. A group of choices
 *   shares the `NavRow` its caller wraps it in (left / right between them); a lone one takes a row of its own.
 */
/** ★★ b101 ELECTRIC NOTCH's hint (Stuart 12-04) — the web's enNote says the same. */
/** ★★★ b103 the web's #autoStyleSeg titles, said once under the row. */
const AUTO_STYLE_HELP: Record<0 | 1 | 2, string> = {
  0: 'AUTO bandwidth as it has always been: wide on a strong station, narrowing with fades, weak signals and speech.',
  1: 'Cleaner: less noise at the cost of clarity. On AM, AUTO prefers 3.5–5 kHz and opens wider only on a rock-solid station.',
  2: 'Fidelity: more treble at the cost of noise. AUTO stays wide and rides the fades; it still cuts for a neighbour, a whistle or a carrier.',
};
const ELECTRIC_NOTCH_HELP = 'Removes mains hum and buzz — 50 / 60 Hz and its harmonics. Pick the grid the hum comes from: a station abroad may be on the other one.';
function Toggle(p: ToggleProps) {
  const row = React.useContext(RowCtx);
  return row >= 0 ? <ToggleKey {...p} /> : <NavRow><ToggleKey {...p} /></NavRow>;
}
function ToggleKey({ label, on, onPress, padH = 16, marginLeft, a11y }: ToggleProps) {
  const pt = usePopupTheme();
  const C = audioC(pt);
  const retain = useRisingPressRetention();
  const { focused, viewRef } = useNavButton(onPress);
  const ring = useNavFocus().ring;
  if (pt.metal) {
    return (
      <PopupKey ref={viewRef as any} focused={focused} label={label} active={on} pip onPress={onPress} hitSlop={8} height={30} fontSize={10}
        accessibilityLabel={a11y} style={{ minWidth: padH >= 16 ? 58 : 44, marginLeft }} />
    );
  }
  return (
    <TouchableOpacity ref={viewRef as any} onPress={onPress} hitSlop={marginLeft != null ? 6 : 8} accessibilityLabel={a11y}
      pressRetentionOffset={retain}
      style={{ paddingHorizontal: padH, paddingVertical: 4, borderRadius: 6,
               ...(marginLeft != null ? { marginLeft } : null),
               backgroundColor: on ? pt.gold.sel : 'transparent',
               borderWidth: 1, borderColor: on ? pt.gold.sel : C.muted,
               ...(focused ? { borderColor: ring, borderWidth: 2, margin: -1, ...(marginLeft != null ? { marginLeft: marginLeft - 1 } : null) } : null) }}>
      <Text style={{ color: on ? '#000' : C.muted,
                     fontFamily: 'Atkinson Hyperlegible', fontSize: 11, letterSpacing: 1 }}>
        {label}
      </Text>
    </TouchableOpacity>
  );
}

export interface AudioSheetProps {
  visible:  boolean;
  onClose:  () => void;
  /** iOS Modal onDismiss — fires after the sheet is fully gone. SDRScreen uses
   *  it to present the recording share sheet only once no RN modal is up (else
   *  the native share VC presents over this Modal and wedges touch handling). */
  onDismiss?: () => void;
  serverType?: string;         // 'ubersdr' | 'owrx' | 'kiwi' | 'web888'
  /** Meter display mode — squelch readouts follow it (S-units when 'smeter'), while the value SENT
   *  to the backend stays in its native unit. */
  signalMode?: 'snr' | 'smeter' | 'dbfs';
  /** Live meter bus — so the squelch controls can show the CURRENT signal (this sheet covers the
   *  signal bar, so you'd otherwise be setting the gate blind). */
  meterBus?: MeterBus;
  isLocal?:  boolean;          // V4 local hardware
  /** FM-DX: only REC + Recordings apply (no client DSP / squelch / notch). */
  recordingOnly?: boolean;

  // Client-side NR/NB (UberSDR only)
  nr?:   boolean;
  onNr?: (mode: 'off' | 'nr') => void;
  nb?:   boolean;
  onNb?: (on: boolean) => void;
  /** ★ The audio-menu NOISE BLANKER (VibeServer, every mode but WFM) — the web's nbxBtn. */
  nbx?:   boolean;
  onNbx?: (on: boolean) => void;
  /** ★ NFM audio — true = VOICE (300 Hz-3 kHz), false = RAW. The web's nfmVoiceBtn. Passed only in
   *  NFM, on a server that has reported the setting. */
  nfmVoice?:   boolean;
  onNfmVoice?: (on: boolean) => void;

  // Recording
  recording?:   boolean;
  onRec?:       () => void;
  /** ★★★ V12 PAGE runs (Android, the phone's own radio): the engine sends silence, so REC records silence — said here. */
  pagingRecSilent?: boolean;
  recSeconds?:  number;
  onRecordings?: () => void;
  /** ★★ V12 RECORD BUFFER — 0 (Off) / 30 / 60 s held before the tap (hooks/useRecordBuffer). App-wide. Every backend:
   *  it holds what a recording captures, so wherever REC works, so does this. Hidden when the screen passes no handler. */
  recBuffer?:   RecordBufferSeconds;
  onRecBuffer?: (s: RecordBufferSeconds) => void;
  /** ★★★ V12 PER-VFO RECORDING: set while VFO B is on, on a server that records each VFO on its own — REC becomes VFO
   *  A's and a REC B row appears, each with its own clock (`aAt`/`bAt`: when it started, ms, or null). */
  vfoRec?: { aAt: number | null; bAt: number | null; onRecA: () => void; onRecB: () => void } | null;

  // Squelch variants (gated by backend)
  snrSquelch?:   number;  onSnrSquelch?:   (v: number) => void;
  localSquelch?: number;  onLocalSquelch?: (db: number) => void;
  localNR?:      number;  onLocalNR?:      (level: number) => void;
  /** ★★★ Adaptive NR (VibeServer): lit while on; absent handler = not offered (no button). */
  nrAuto?: boolean; onNrAuto?: (on: boolean) => void;
  kiwiSquelch?:  number;  onKiwiSquelch?:  (v: number) => void;
  /** Squelch dragged to a 0..1 position on the meter (-1 = dragged off / Off). SDRScreen owns the
   *  position→native-unit conversion, since it owns the forward mapping the red line is drawn from. */
  /** Normalised 0..1 along the meter, or -1 for off. Not a coordinate. */
  onSquelchDrag?: (v: number) => void;
  /** The drag gesture ended — releases the frozen noise floor. */
  onSquelchDragEnd?: () => void;
  /* ── AUTO SQUELCH ─────────────────────────────────────────────────────────────────────────────
   * ★★★ THE ALGORITHM IS NOT HERE. SDRScreen owns it, because it owns the channel figure, the noise
   *     floor and the one per-backend threshold map — see briefs/BRIEF-auto-squelch.md. This sheet
   *     only draws the switch, the margin and what the tracker has decided. */
  sqlAuto?: boolean;
  onSqlAuto?: (on: boolean) => void;
  /** ABOVE NOISE, dB. "Margin" is what the code and OpenWebRX call it and it means nothing to a
   *  listener; 4-20, and the default is measured (see SQL_AUTO_MARGIN_DEFAULT). */
  sqlAutoMargin?: number;
  onSqlAutoMargin?: (db: number) => void;
  /** ★★ Does this backend give a channel figure the tracker can steer from? False = the toggle is
   *  drawn DISABLED WITH THE REASON. ✗ Never silently dead: a switch that does nothing reads as a
   *  broken feature, which is the same rule as AGENTS.md's control that works on one radio only. */
  sqlAutoOk?: boolean;
  fmSquelch?:    number;  onFmSquelch?:    (v: number) => void;
  isFmMode?:     boolean;

  // Auto-notch (all backends)
  notchOn?: boolean;
  onNotch?: (on: boolean) => void;
  /** ★★ b101 ELECTRIC NOTCH — mains hum / buzz (the server's vibedsp/mains_notch.h), this listener's: on / off and the grid
   *  (50 | 60). Passed only where the server reports it; absent = no row. */
  electricNotch?: { on: boolean; hz: 50 | 60; onToggle: (on: boolean) => void; onHz: (hz: 50 | 60) => void };
  /** ★★★ b103 AUTO BANDWIDTH STYLE (the web's #autoStyleSeg): only where the server reports it, AM family + SSB voice. */
  autoStyle?: { v: 0 | 1 | 2; onSet: (v: 0 | 1 | 2) => void };
  /** ★★ V12 BINAURAL TUNING — the audio leans toward the ear on the side the signal lies, centring as you tune
   *  onto it (services/binauralOffset.ts). Every backend: it runs on the audio the app plays. SDRScreen passes
   *  the handler only in a mode with an offset source (not DAB, not FM-DX), so the row hides rather than sit
   *  there doing nothing. */
  binaural?: boolean;
  onBinaural?: (on: boolean) => void;
  /** ★★ b101 BINAURAL AM / BINAURAL I/Q (VibeServer, per listener — services/binauralModes.ts). The handler is passed
   *  only in a mode the server lists for this listener; absent = no row. ★★★ All four ear switches may be on at once —
   *  they are LAYERS (binauralModes.ts lrLayer): a second VFO on screen → VFO STEREO; else on the signal → these; else
   *  Binaural Tuning. A press touches its own switch only. */
  binauralAm?: boolean;
  onBinauralAm?: (on: boolean) => void;
  binauralIq?: boolean;
  onBinauralIq?: (on: boolean) => void;
  /** ★★ V12 VFO A/B's STEREO switch — the lower-frequency VFO in the left ear, the higher in the right (on, the
   *  default); off = both VFOs in both ears. Beside binaural, remembered per device like it. Passed only where the
   *  server offers VFO A/B. `vfoABOn` = VFO B is on now (binaural stands aside while it is — the note says so). */
  vfoStereo?: boolean;
  onVfoStereo?: (on: boolean) => void;
  /** ★★ 12-14 the output is mono (the server mixes both VFOs — watch state monoOut): the web's abMonoHint line. */
  vfoMonoOut?: boolean;
  vfoABOn?: boolean;
  /** ★★ V12 TWO SERVERS AT ONCE — the TWO SERVERS row (Stuart: "if the user has chosen mono audio between both servers
   *  so no stereo separation"): stereo = server 1 left, server 2 right (the default); mono = both in both ears.
   *  Passed only while two servers are playing — nowhere else would it do anything. Remembered per device. */
  dualStereo?: boolean;
  onDualStereo?: (on: boolean) => void;
  /** ★★ V12 TWO SERVERS: THIS server's own mute (Stuart, 2026-10-28: "right now if i mute a server it does both
   *  together"). Only this server goes quiet; the other plays on, centred. Passed only while two servers are playing —
   *  and then the Mac's MUTE key is this server's mute too (the VOLUME fader stays the whole app's). */
  dualMuted?: boolean;
  onDualMute?: (on: boolean) => void;
  /** ★★ V12 VFO A/B round 3 — A SQUELCH ROW FOR EACH VFO while VFO B is on (Stuart, 2026-10-27: "the 2 VFO's can they
   *  have their own squelch and auto squelch options which show in the audio menu when the 2nd VFO is active"), each
   *  labelled with its letter in its needle colour, each with its own AUTO SQUELCH and a MUTE ("the ability to mute a
   *  VFO that is decoding"). The A row is the ordinary local squelch props (A's whichever VFO is tuned); the B row's
   *  handlers are here; both read their levels from the meter bus's `ab`. Absent = one VFO: exactly as before. */
  vfoRows?: {
    colourA: string; colourB: string; muteA: boolean; muteB: boolean;
    /** ★★ Which VFO is decoding (its row label says DEC) — decode on either VFO. */
    decA?: boolean; decB?: boolean;
    onMute: (v: 'A' | 'B', on: boolean) => void;
    /** ★ b101 A's row drag on the row's own (level) map — absent = onSquelchDrag. */
    onDragA?: (v: number) => void;
    onDragB: (v: number) => void; autoB: boolean; onAutoB: (on: boolean) => void; autoOkB: boolean;
    /** ★★★ The A ⟷ B BALANCE (−1 all A … +1 all B) — a row right under the two squelch rows. `onBalance` absent = this
     *  server does not take it (hwinfo watchBal): no row, never a dead one. */
    balance?: number; onBalance?: (b: number) => void;
    /** ★★★ beta93 VFO B's OWN NR / AUTO NOTCH / NOISE BLANKER (Stuart, 2026-11-24: "maybe needs two sets of nr/nb controls
     *  for each vfo"). Present = the server reports B's own: the NR / AUTO NOTCH / NOISE BLANKER rows become VFO A's
     *  (tagged) and a B row follows each. Absent (an older server) = one set, as before — never a dead B control. */
    dspB?: { nrLevel: number; onNr: (level: number) => void; notch: boolean; onNotch: (on: boolean) => void;
             nbx?: boolean; onNbx?: (on: boolean) => void };
  };

  /** ★★ FM DE-EMPHASIS AND WFM STEREO LIVE HERE, NOT IN THE HARDWARE PANEL. They are not
   *  properties of the radio — they act on OUR demodulator, which is why they applied to a
   *  SpyServer too where most of that panel does not. The web client has always grouped them
   *  with volume, uncompressed audio, NR and the auto-notch, and the app had them under the
   *  radio's cog; Stuart, 2026-08-02: "to better line up with the web client… in the web client
   *  these buttons are where they should be." Moved (from LocalHardwarePanel §FM DE-EMPHASIS). */
  /** ★★ UNCOMPRESSED AUDIO — SHOWN ONLY WHEN THE SERVER SAYS THE LISTENER MAY CHOOSE.
   *  The owner's policy is three-way ('off' / 'choice' / 'compat') and only 'choice' means a
   *  switch belongs here; 'compat' is an automatic fallback with no control, and 'off' never
   *  offers it at all. SDRScreen passes undefined for anything but 'choice', which HIDES the row
   *  rather than disabling it — a greyed control still reads as an offer, and this one spends the
   *  OWNER's uplink (~187 KB/s against Opus's ~8), not ours.
   *  ★ Hans identified Opus by ear on first listen, which is why this exists at all. */
  rawAudio?: boolean;
  onRawAudio?: (on: boolean) => void;
  /** ★★★ RAW IQ OUT — this session's channel as an rtl_tcp stream, for a decoder we do not carry.
   *  Offered only when the owner allows it (SDRScreen passes undefined otherwise). `iq` is the
   *  server's answer: the LAN address, or a pairing code for the VibeIQ bridge through the tunnel. */
  iq?: { on: boolean; rate?: number; host?: string; port?: number; code?: string; public?: boolean } | null;
  onIqOut?: (on: boolean, rate: number) => void;
  iqLocal?: boolean;           // we are on the owner's network: wider rates are on offer
  deemph?: number;             // FM de-emphasis tau, SECONDS (0 = off, 50e-6, 75e-6)
  onDeemph?: (tau: number) => void;
  stereo?: boolean;            // WFM stereo on, vs forced mono
  onStereo?: (on: boolean) => void;
  // ── The broadcast-FM treatments (VibeServer 3.1) ────────────────────────────────────────────
  // ★★★ FOUR FAULTS, FOUR SWITCHES. NR answers continuous NOISE, IMS a REFLECTION too weak for CEQ, CEQ a
  //     REFLECTION, NB IMPULSES — and measured on the server they want OPPOSITE actions, so one
  //     combined control would be wrong as well as unhelpful. All four default ON and each declines
  //     to act unless its own evidence says it will help, so the switches exist for A/B rather than
  //     for daily use (asked for by TGCFabian via the FM-DX community).
  // ★ Absent handlers = a backend without them (Kiwi, OWRX, FM-DX): the rows simply do not draw,
  //   rather than offering controls that cannot work.
  /** ★★★ 12-12 the FM 'NR' (wsp) OFF-SWITCH: present only while the server reports it ON (SDRScreen, WspOffSwitch). */
  onFmWspOff?: () => void;
  fmIms?: boolean;  onFmIms?: (on: boolean) => void;
  fmAutoBw?: boolean;  onFmAutoBw?: (on: boolean) => void;
  /** ★★ V12 `amSyncLine` = what the AM family's carrier lock and auto bandwidth are doing (amSyncReadout), or empty. */
  amSyncLine?: string;
  /** ★★ 12-17 the mode for the line read from amSyncStore (SDRScreen) — given, it wins over `amSyncLine`. */
  amSyncMode?: string;
  fmCeq?: boolean;  onFmCeq?: (on: boolean) => void;
  fmNb?: boolean;   onFmNb?: (on: boolean) => void;

  // OWRX server-side squelch (dB) + NR (threshold dB)
  onOwrxSquelch?: (db: number) => void;
  /** OpenWebRX's own one-shot auto squelch (current level + 10 dB on the server). */
  onOwrxSquelchAuto?: () => void;
  /** The display trim, dB — the OWRX squelch slider lives on the SAME trimmed scale as the
   *  SIGNAL readout above it, and the server is sent the raw figure (DL8LDN, 2026-09-14). */
  visualGain?: number;
  onOwrxNr?:      (threshold: number) => void;
  owrxDspDefaults?: { squelchDb?: number; nrEnabled?: boolean; nrThreshold?: number; seq: number };

  // UberSDR server-side NR (DSP insert)
  serverDspEnabled?:  boolean;
  serverDspFilter?:   string;
  serverDspParams?:   Record<string, string>;
  dspFilters?:        DspFilterDesc[];
  dspError?:          string | null;
  onServerDsp?:       (enabled: boolean) => void;
  onServerDspFilter?: (name: string) => void;
  onServerDspParam?:  (name: string, value: string) => void;
  /** ★★★ ASK BEFORE TUNING (docs/TUNING-ETIQUETTE.md): on a shared tuner the server's DSP (NR, notch, noise
   *  blankers, NFM voice, de-emphasis, stereo, the broadcast-FM row) is everybody's, so those rows are dimmed while
   *  the server has not let this listener in. The handlers are gated in SDRScreen (askGate → the nudge). Squelch,
   *  recording, uncompressed audio and raw IQ are this listener's own and stay live. */
  askLocked?: boolean;
  /** ★★★ 12-12 A DIGITAL MODE IS PLAYING (DAB, DRM, FreeDV, M17, DV — utils/digitalAudio.ts): its audio arrives finished
   *  and NR / NB / the notches are held off, so the NOISE section is replaced by this one line (the web's .dabNoiseNote). */
  digitalNote?: string;
}


/* ★★★ 12-24 AUDIO SHAPING (Stuart: "they go into the audio menu and they open as a separate card so the audio menu doesnt become
 *  huge … some EQ presets for SSB voice AM music FM/DAB Music NFM Voice etc"). The listener's
 *  own sound, LAST before the headphones: EQ → preamp → compressor → limiter (vibedsp/audio_shaping.h, native).
 *  Shaping = this device only; the AUDIO menu's other controls shape the SIGNAL. Kept natively (getAudioShaping /
 *  setAudioShaping) — this pane only reads it on open and writes on a change. The EQ is a native view (VibeShapingView): the
 *  analyser's columns, the received audio, with each column's slider beneath it. */
const SHAPING_VIEW = (() => {
  if (Platform.OS !== 'ios') return null;
  try {
    const has = !!(UIManager as unknown as { hasViewManagerConfig?: (n: string) => boolean }).hasViewManagerConfig?.('VibeShaping') || !!UIManager.getViewManagerConfig?.('VibeShaping');
    return has ? requireNativeComponent<{ bands: number[]; ink: string; calm: boolean; style?: object;
      onBandChange?: (e: { nativeEvent: { band: number; db: number; done: boolean } }) => void }>('VibeShaping') : null;
  } catch { return null; }
})();
/** True where this build can shape audio (the native EQ view and the shaper are in the app). */
export const SHAPING_OFFERED = !!SHAPING_VIEW;
const COMP_NAMES = ['OFF', 'LIGHT', 'HEAVY'];
const COMP_HELP = [
  'No compression: the station\'s own dynamics.',
  'Light: evens out fading and a loud station after a quiet one, without being heard working.',
  'Heavy: holds speech up through deep fades and a noisy room. Music loses its dynamics.',
];
function useShapingSummary(visible: boolean): string {
  const [txt, setTxt] = useState('');
  useEffect(() => {
    if (!visible) return;
    const read = () => { readShaping().then((d) => setTxt(shapingSummary(d.cfg, d.user))).catch(() => {}); };
    read(); return subscribeShaping(read);
  }, [visible]);
  return txt;
}

function ShapingPane({ onBack, ink }: { onBack: () => void; ink: string }) {
  const st = usePopupStyles(makeSt);
  const pt = usePopupTheme();
  const C = audioC(pt);
  const calm = useReduceMotion();
  const [cfg, setCfg] = useState<ShapingCfg>(SHAPING_FLAT);
  const [user, setUser] = useState<UserPreset[]>([]);
  const [naming, setNaming] = useState<string | null>(null);   // the SAVE AS name being typed (null = not saving)
  const [delArm, setDelArm] = useState(false);                // DELETE asks twice
  const [auto, setAuto] = useState(false);                    // AUTO SWITCH EQ (shapingStore)
  const [byMode, setByMode] = useState<Record<string, { preset: string }>>({});
  const [grp, setGrp] = useState<string | null>(currentGroup());
  const [assignOpen, setAssignOpen] = useState(false);        // the ASSIGN EQ TO list
  const [assigned, setAssigned] = useState<string | null>(null);   // the family just given the EQ (a ✓ for a moment)
  useEffect(() => { if (!assigned) return; const t = setTimeout(() => setAssigned(null), 2500); return () => clearTimeout(t); }, [assigned]);                    // the room view shown (off by default: costs nothing then)
  useEffect(() => {
    // ★ read on open, and again whenever the widget card or a change of mode moves the shaping
    const read = () => { readShaping().then((d) => { setCfg(d.cfg); setUser(d.user); setAuto(d.auto); setByMode(d.byMode); setGrp(currentGroup()); }).catch(() => {}); };
    read(); return subscribeShaping(read);
  }, []);
  useEffect(() => { if (!delArm) return; const t = setTimeout(() => setDelArm(false), 3000); return () => clearTimeout(t); }, [delArm]);
  const saveUser = (name: string) => {
    name = name.trim().slice(0, 20); if (!name) return;
    const same = user.find((p) => p.name.toLowerCase() === name.toLowerCase());   // ★ the same name = overwrite it
    if (!same && user.length >= USER_PRESETS_MAX) return;   // the note under the name box says why
    const p: UserPreset = { id: same?.id ?? `u${Date.now().toString(36)}`, name, bands: cfg.bands.slice(), trim: cfg.trim };
    const next = same ? user.map((x) => (x.id === same.id ? p : x)) : [...user, p];
    setUser(next); setNaming(null);
    setCfg((c) => ({ ...c, preset: p.id }));
    void writeShaping({ user: next, preset: p.id }, true);
  };
  const deleteUser = (id: string) => {
    const next = user.filter((p) => p.id !== id);
    setUser(next); setDelArm(false);
    setCfg((c) => ({ ...c, preset: 'custom' }));   // ★ the sound stays as it is; only the name goes
    void writeShaping({ user: next, preset: 'custom' }, true);
  };
  const isUser = user.some((p) => p.id === cfg.preset);
  const push = useCallback((patch: Partial<ShapingCfg>) => {
    setCfg((c) => ({ ...c, ...patch }));
    void writeShaping(patch, true);
  }, []);
  const pick = (id: string) => {
    setNaming(null); setDelArm(false);
    const p = SHAPING_PRESETS.find((x) => x.id === id) ?? user.find((x) => x.id === id); if (!p) return;
    push({ preset: p.id, bands: [...('db' in p ? p.db : p.bands)], trim: p.trim });
  };
  const View_ = SHAPING_VIEW;
  return (
    <View style={{ alignSelf: 'stretch', width: '100%' }}>
      <BtnRow>
        <Btn label="‹ AUDIO" onPress={onBack} />
        <Text style={[st.bwLabel, { flex: 1, textAlign: 'right' }]}>AUDIO SHAPING</Text>
      </BtnRow>
      <Text style={[st.bwLabel, { opacity: 0.6, marginTop: 2, width: '100%' }]}>Your own sound, applied last, on this device only. Recordings keep the sound as it was received.</Text>

      <SectionLabel label="PRESET" />
      <NavRow><View style={[st.btnRow, { flexWrap: 'wrap' }]}>
        {SHAPING_PRESETS.map((p) => (
          <SegBtn key={p.id} label={p.name.toUpperCase()} active={cfg.preset === p.id} onPress={() => pick(p.id)} />
        ))}
        {user.map((p) => (
          <SegBtn key={p.id} label={p.name.toUpperCase()} active={cfg.preset === p.id} onPress={() => pick(p.id)} />
        ))}
        {cfg.preset === 'custom' && <SegBtn label="CUSTOM" active onPress={() => {}} />}
      </View></NavRow>
      {naming !== null ? (
        <BtnRow end>
          <TextInput value={naming} onChangeText={setNaming} autoFocus maxLength={20} placeholder="Name this EQ"
            placeholderTextColor="rgba(255,255,255,0.35)" returnKeyType="done" onSubmitEditing={() => saveUser(naming)}
            accessibilityLabel="Name for your EQ"
            style={[st.bwLabel, { flex: 1, borderWidth: 1, borderColor: 'rgba(255,255,255,0.25)', borderRadius: 6, paddingHorizontal: 8, paddingVertical: 6, fontSize: 13 }]} />
          <Btn label="SAVE" onPress={() => saveUser(naming)} />
          <Btn label="CANCEL" onPress={() => setNaming(null)} />
        </BtnRow>
      ) : (cfg.preset === 'custom' || isUser) && (
        <BtnRow end>
          {cfg.preset === 'custom' && (
            <Btn label="SAVE AS…" onPress={() => { setDelArm(false); setNaming(`My EQ ${user.length + 1}`); }} />
          )}
          {isUser && (
            <Btn label={delArm ? 'TAP AGAIN TO DELETE' : 'DELETE'} onPress={() => (delArm ? deleteUser(cfg.preset) : setDelArm(true))} />
          )}
        </BtnRow>
      )}
      {/* ★★ ASSIGN EQ TO + AUTO SWITCH EQ (Stuart 12-24) — two keys next to the presets; the list opens only when asked */}
      <BtnRow end>
        <Btn label={assignOpen ? 'ASSIGN EQ TO ▴' : 'ASSIGN EQ TO ▾'} onPress={() => setAssignOpen((o) => !o)} />
        <View style={{ flex: 1 }} />
        {/* ★ Stuart 12-24: "just make the button say Auto EQ then light it up when active" */}
        <Toggle label="AUTO EQ" on={auto} padH={10}
          onPress={() => { const a = !auto; setAuto(a); void writeShaping({ auto: a }, true); }}
          a11y={auto ? 'Auto EQ on: each mode switches to its assigned EQ. Tap to turn off' : 'Auto EQ off: tap to switch to each mode\'s assigned EQ when the mode changes'} />
      </BtnRow>
      {assignOpen && (
        <View style={{ width: '100%' }}>
          {MODE_GROUPS.map((g) => {
            const has = byMode[g.id];
            const name = has ? (has.preset === 'custom' ? 'Custom' : presetName(has.preset, user) || 'Custom') : '';
            return (
              <BtnRow key={g.id} end>
                <Btn label={g.label} onPress={() => {
                  void assignEq(g.id).then(() => { setAssigned(g.id); setAssignOpen(false); });
                }} />
                <Text style={[st.bwLabel, { flex: 1, textAlign: 'right', opacity: has ? 0.85 : 0.4 }]}>
                  {g.id === grp ? '● ' : ''}{has ? name : 'Nothing assigned'}
                </Text>
              </BtnRow>
            );
          })}
          <Text style={[st.bwLabel, { opacity: 0.6, marginTop: 2, width: '100%' }]}>Tap a mode to give it the EQ that is on now.{grp ? ' ● is the mode you are on.' : ''}</Text>
        </View>
      )}
      {assigned && !assignOpen && (
        <Text style={[st.bwLabel, { opacity: 0.85, marginTop: 2, width: '100%' }]}>✓ {MODE_GROUPS.find((g) => g.id === assigned)?.label}: {shapingSummary({ ...cfg, preamp: 0, comp: 0 }, user).replace('Off', 'Flat')}{auto ? '' : ' — turn AUTO EQ on to use it'}</Text>
      )}
      {naming !== null && user.length >= USER_PRESETS_MAX && !user.some((p) => p.name.toLowerCase() === naming.trim().toLowerCase()) && (
        <Text style={[st.bwLabel, { opacity: 0.6, width: '100%' }]}>{USER_PRESETS_MAX} saved EQs is the most: save over one by giving its name, or delete one first.</Text>
      )}

      <SectionLabel label="EQUALISER" />
      {View_ && (
        <View_ style={{ height: 230, width: '100%', marginTop: 4 }} bands={cfg.bands} ink={ink} calm={calm}
          onBandChange={(e) => {
            const { band, db, done } = e.nativeEvent;
            if (band < 0 || band > 14) return;
            setCfg((c) => {
              const bands = c.bands.slice(); bands[band] = db;
              const preset = c.preset === 'custom' ? 'custom' : (presetBands(c.preset, user)?.[band] === db ? c.preset : 'custom');
              // ★ the view already set the shaper; save when the finger lifts (and keep the base preset's level match)
              if (done) void writeShaping({ bands, preset }, true);
              return { ...c, bands, preset };
            });
          }} />
      )}
      <Text style={[st.bwLabel, { opacity: 0.6, marginTop: 4, width: '100%' }]}>Each column is the received sound in that band. Drag its slider: red is a boost, faded is a cut. Double-tap a slider for 0 dB.</Text>

      <View style={st.bwRow}>
        <Text style={[st.bwLabel, { width: 64 }]}>PREAMP</Text>
        <NavSlider style={st.bwSlider} minimumValue={-6} maximumValue={12} step={0.5} value={cfg.preamp}
          onValueChange={(v: number) => push({ preamp: Math.round(v * 2) / 2 })}
          minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
        <Text style={[st.bwVal, { minWidth: 52 }]}>{cfg.preamp === 0 ? '0 dB' : `${cfg.preamp > 0 ? '+' : ''}${cfg.preamp.toFixed(1)} dB`}</Text>
      </View>

      <SectionLabel label="COMPRESSOR" />
      <NavRow><View style={st.btnRow}>
        {COMP_NAMES.map((n, i) => <SegBtn key={n} label={n} active={cfg.comp === i} onPress={() => push({ comp: i })} />)}
      </View></NavRow>
      <Text style={[st.bwLabel, { opacity: 0.6, marginTop: 2, width: '100%' }]}>{COMP_HELP[cfg.comp] ?? ''} A limiter after it always keeps the output under −1 dBFS, so a boost never clips.</Text>


      <BtnRow end>
        <Btn label="RESET TO FLAT" onPress={() => push({ ...SHAPING_FLAT })} />
      </BtnRow>
    </View>
  );
}

export default function AudioSheet({
  visible, onClose, onDismiss, serverType = 'ubersdr', signalMode = 'smeter', meterBus, isLocal = false, recordingOnly = false,
  nr = false, onNr, nb = false, onNb, nbx = false, onNbx, nfmVoice = true, onNfmVoice,
  recording = false, onRec, pagingRecSilent = false, recSeconds = 0, onRecordings, recBuffer = 0, onRecBuffer, vfoRec = null,
  snrSquelch = -999, onSnrSquelch,
  localSquelch = -100, onLocalSquelch,
  localNR = 0, onLocalNR, nrAuto = false, onNrAuto,
  kiwiSquelch = 0, onKiwiSquelch, onSquelchDrag, onSquelchDragEnd,
  sqlAuto = false, onSqlAuto, sqlAutoMargin = 12, onSqlAutoMargin, sqlAutoOk = false,
  fmSquelch = -999, onFmSquelch, isFmMode = false,
  notchOn = false, onNotch, electricNotch, autoStyle, binaural = false, onBinaural,
  binauralAm = false, onBinauralAm, binauralIq = false, onBinauralIq, vfoStereo = true, onVfoStereo, vfoMonoOut = false, vfoABOn = false, vfoRows,
  dualStereo = true, onDualStereo, dualMuted = false, onDualMute,
  deemph = 50e-6, onDeemph, stereo = true, onStereo,
  onFmWspOff, fmIms, onFmIms, fmCeq, onFmCeq, fmNb, onFmNb, fmAutoBw, onFmAutoBw, amSyncLine: amSyncLineProp, amSyncMode,
  rawAudio = false, onRawAudio, iq = null, onIqOut, iqLocal = false,
  onOwrxSquelch, onOwrxSquelchAuto, onOwrxNr, owrxDspDefaults, visualGain = 0,
  serverDspEnabled = false, serverDspFilter = '', serverDspParams = {},
  dspFilters = [], dspError = null, onServerDsp, onServerDspFilter, onServerDspParam, askLocked = false, digitalNote,
}: AudioSheetProps) {
  const amSyncStored = useAmSyncShown();   // ★★ 12-17 amSyncStore.ts
  const amSyncLine = amSyncMode !== undefined ? amSyncReadout(amSyncStored, amSyncMode) : amSyncLineProp;
  const askDim = askLocked ? { opacity: 0.35 } : null;   // ★ ask before tuning — see the prop
  const dspB = vfoRows?.dspB;   // ★★★ beta93 VFO B's own NR / notch / blanker set (absent = one set, as before)
  const st = usePopupStyles(makeSt);
  const pt = usePopupTheme();
  const sheetDrag = useSheetDrag(onClose);   // ★ the grab handle drags the sheet closed (PopupShell)
  const C = audioC(pt);
  const [iqRate, setIqRate] = useState(48000);   // ★ raw IQ out: the rate to ask for
  /* ★★★ ADAPTIVE NR PRESSED WITH NR OFF (Stuart 12-02): nothing to adapt — the button stays unlit, nothing is sent, and
   *  the NR slider's row flashes ONCE (~0.6 s, the slider's own gold) to say "set me first". Reduce Motion: a steady
   *  outline for the same moment instead of a pulse. */
  const reduceMotion = useReduceMotion();
  const nrFlash = useRef(new Animated.Value(0)).current;
  const nrFlashT = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  useEffect(() => () => { if (nrFlashT.current) clearTimeout(nrFlashT.current); }, []);
  const flashNr = useCallback(() => {
    nrFlash.stopAnimation();
    if (nrFlashT.current) clearTimeout(nrFlashT.current);
    if (reduceMotion) {
      nrFlash.setValue(1);
      nrFlashT.current = setTimeout(() => nrFlash.setValue(0), 600);
      return;
    }
    nrFlash.setValue(0);
    Animated.sequence([
      Animated.timing(nrFlash, { toValue: 1, duration: 150, useNativeDriver: true }),
      Animated.timing(nrFlash, { toValue: 0, duration: 450, useNativeDriver: true }),
    ]).start();
  }, [nrFlash, reduceMotion]);
  const { theme: t } = useTheme();
  const insets = useSafeAreaInsets();
  /* ★★★ THE SHEET MUST FIT THE SCREEN IT IS ON. In landscape on a phone it was taller than the screen: its
   *  top reached the status bar, where the handle sits under iOS's notification-centre swipe, and CLOSE was
   *  pushed below the bottom where no scroll could reach it — with no backdrop left to tap either (Stuart,
   *  2026-10-02). Now the sheet stops short of the top edge and the settings list gives up the height, so
   *  the title, its ✕ and CLOSE are always on screen. */
  const { width: winW, height: winH } = useWindowDimensions();
  const landscape = winW > winH;
  const sheetMaxH = winH - Math.max(insets.top, landscape ? 28 : 12);
  const surf = usePopupSurface();
  const metalFrame = usePopupFrame(16, true);
  const isOwrx = serverType === 'owrx';
  const isKiwi = isKiwiProtocol(serverType);   // Web-888 has the same DSP surface
  /* ★★★ BOTH PLATFORMS. I hid these on Android on the strength of a COMMENT that said the port was
   *  pending — "Android: accepted no-op (port pending)" beside the two handlers in SDRScreen. It
   *  is stale: VibeStreamModule.setNrMode/setNoiseBlanker set nrMode/nbOn on VibeStreamService,
   *  and the decode path applies them through VibeDSP.kt. The port landed and the comment did not
   *  move. Stuart caught it (2026-09-24) — "nr/nb should also work on android".
   *  ★ The lesson is the file's own: a comment is not evidence. The code two files away was. */
  const uberDsp = !recordingOnly && !isOwrx && !isLocal && !isKiwi;
  /** ★ 12-03 the NOISE group (NR · NB · AN) has a heading and a closing rule only when it has a row to hold. */
  const noiseGroup = uberDsp || isOwrx || !!onLocalNR || !!onNbx || !!onNotch;

  // Live signal reading — this sheet covers the signal bar, so show the CURRENT level next to the
  // squelch control (set the gate just above where speech sits / just below where noise shows).
  // ★ Only while the sheet is OPEN (the diet, G35): the sheet stays mounted, and subscribed it re-rendered all of
  //   itself on every meter sample (~40 a second) behind a closed Modal.
  // ★ 12-17 with the native meter, the bus carries no per-frame readings — read the native board while the sheet is up
  const jsM = useMeters(visible && !NATIVE_METERS ? meterBus : undefined);
  const natM = useNativeMeterValues(visible && NATIVE_METERS);
  const liveM = NATIVE_METERS ? natM : jsM;
  const liveSig = liveM ? meterText(signalMode, liveM) : '';

  // Squelch readout in the DISPLAYED meter unit (S-units when the meter shows S-meter), while the
  // slider's value stays in the backend's NATIVE unit for the wire. dBm/dBFS → S (S9 = −73, 6 dB/S).
  // ★ The meters' one S-meter formatter (constants/meters.ts), not a second copy of the calibration.
  const sqlDisp = (v: number) => (signalMode === 'smeter' ? sMeterText(v) : `${Math.round(v)}dB`);

  // OWRX squelch/NR sliders — seeded from the server/profile preset (keyed on
  // seq so a profile switch re-syncs even when the new preset equals the old).
  const [owrxSql, setOwrxSql] = useState(-150);
  const [owrxNr,  setOwrxNr]  = useState(0);
  useEffect(() => {
    if (!owrxDspDefaults) return;
    if (owrxDspDefaults.squelchDb !== undefined) setOwrxSql(owrxDspDefaults.squelchDb);
    if (owrxDspDefaults.nrThreshold !== undefined) {
      setOwrxNr(owrxDspDefaults.nrEnabled ? owrxDspDefaults.nrThreshold : 0);
    }
  }, [owrxDspDefaults?.seq]);   // eslint-disable-line react-hooks/exhaustive-deps

  // NR — off ⇄ on (VibeSDR's own NR, vibedsp/voice_clean; the separate NR2 / "WebSDR NR" variants were retired
  // 2026-12-02). SERV is locked while the server DSP section is on.
  const [nrMode, setNrMode] = useState<'off' | 'nr' | 'serv'>(
    serverDspEnabled ? 'serv' : nr ? 'nr' : 'off'
  );
  const cycleNr = useCallback(() => {
    if (nrMode === 'serv') return;   // locked — server DSP section controls this
    const next = nrMode === 'off' ? 'nr' : 'off';
    setNrMode(next);
    onNr?.(next);
  }, [nrMode, onNr]);
  useEffect(() => {
    if (serverDspEnabled) setNrMode('serv');
    else if (nrMode === 'serv') setNrMode('off');
  }, [serverDspEnabled]);   // eslint-disable-line react-hooks/exhaustive-deps

  // Keyboard / D-pad navigation — shared machinery (PanelNav). Buttons, sliders and
  // the squelch bar all register themselves; the game controller drives this unchanged.
  const { navCtx, scrollProps } = usePanelNav(visible, { onTimeout: onClose });
  const mac = useMacAudio();   // ★ the Mac-only VOLUME / MUTE — onMac false everywhere else
  // ★★★ 12-24 AUDIO SHAPING opens as its own page of this sheet (ShapingPane); closing the sheet comes back to the menu
  const [shapingOpen, setShapingOpen] = useState(false);
  useEffect(() => { if (!visible) setShapingOpen(false); }, [visible]);
  const shapingTxt = useShapingSummary(visible && !shapingOpen);

  return (
    <Modal visible={visible} transparent animationType="none" onRequestClose={onClose}
           onDismiss={onDismiss}
           supportedOrientations={['portrait', 'landscape', 'landscape-left', 'landscape-right']}>
      <RotateSheet><SheetRise>
      {/* ★★★ Transparency OFF: the tap-to-close view stays, the dim goes (PopupScrim). */}
      {/* ★★ NO DIM behind a bottom sheet (Stuart, 2026-10-04): the scrim filled only the space ABOVE the sheet, so on a
          wide window — sheets are capped at 640 pt — the top half went dark and the strips beside the sheet stayed
          clean. "I don't mind not having the transparency layer when the menu is up". The tap-to-close view stays. */}
      <PopupScrim style={st.backdrop} color="transparent" onPress={onClose} onTouchStart={noteTouchInteraction} />
      <Animated.View style={[{ transform: [{ translateY: sheetDrag.y }] }, st.sheet, {
        borderTopColor: pt.metal ? t.barBorder : pt.ink.border,
        // Landscape: keep clear of the Dynamic Island and don't sprawl the full
        // (very wide) width — cap it and centre it.
        paddingLeft: 16 + insets.left, paddingRight: 16 + insets.right,
        paddingBottom: (landscape ? 12 : 40) + insets.bottom,
        ...sheetCap, maxHeight: sheetMaxH,
      }, surf.opaque && !pt.metal && { backgroundColor: surf.fill(SHEET_BG) }, metalFrame,
         metalFrame && { paddingTop: 0 }]}>
        <PopupPlate />
        <PopupHandle drag={sheetDrag} />
        <View style={st.titleRow}>
          <SectionIcon name="audio" size={15} color={pt.metal ? pt.label : pt.ink.section} />
          <Text style={[st.sheetLabel, { color: pt.ink.section, fontFamily: t.font, marginBottom: 0 }, st.sheetLabelMetal]}>
            AUDIO
          </Text>
          {/* ★ A way out at the TOP, in every orientation — CLOSE is at the end of a list that scrolls. */}
          <View style={st.titleClose}>
            {pt.metal ? (
              <PopupKey label="✕" onPress={onClose} height={30} fontSize={14} hitSlop={10}
                accessibilityLabel="Close" style={{ width: 34, paddingHorizontal: 0 }} />
            ) : (
              <TouchableOpacity /* nav-skip: ✕ — Back closes the sheet */ onPress={onClose} hitSlop={10} accessibilityRole="button" accessibilityLabel="Close">
                <Text style={{ fontFamily: t.font, fontSize: 18, color: pt.metal ? t.btnText : pt.gold.close }}>✕</Text>
              </TouchableOpacity>
            )}
          </View>
        </View>

        {/* ★★★ THE INDICATOR'S LANE (popupTokens SCROLL_LANE). It was printed over the NR readout and
            every right-hand key on a Mac with scroll bars always shown (Stuart, 2026-10-01). The sheet's
            16 pt right padding lends the lane, so the rows keep their width. */}
        <ScrollView {...scrollProps} style={[st.scroll, scrollLaneOutset]} contentContainerStyle={scrollLane}
                    keyboardShouldPersistTaps="handled">
        <NavCtx.Provider value={navCtx}>
        {shapingOpen ? (
          <ShapingPane onBack={() => setShapingOpen(false)} ink={hexToRgbStr(pt.ink.section) ?? '230,180,60'} />
        ) : (<>

          {/* ★★★ VOLUME + MUTE — ON A MAC ONLY (services/macAudio.ts). The iPad app on a Mac has no
              volume of its own, so it gets one here; on an iPhone or iPad the system volume is under the
              thumb, and a second one left low would read as a broken app (Stuart). Every backend, FM-DX
              included, plays through the gain this sets; recordings are taken before it. */}
          {mac.onMac && (
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, { width: 56 }]}>VOLUME</Text>
              <NavSlider style={st.bwSlider}
                minimumValue={0} maximumValue={1} step={0.01}
                value={mac.state.volume}
                onValueChange={(v: number) => setMacAudioVolume(v)}
                minimumTrackTintColor={mac.state.muted ? C.track : pt.gold.fill}
                maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
              <Text style={[st.bwVal, { minWidth: 52 }]}>{macVolumeLabel(mac.state)}</Text>
              {/* ★★ Two servers playing: MUTE is THIS server's (the other keeps playing, centred). A whole-Mac mute
                  already on is lifted first — one press, one thing changed. */}
              {onDualMute
                ? <Toggle label="MUTE" on={mac.state.muted || dualMuted} padH={10}
                    onPress={() => { if (mac.state.muted) toggleMacAudioMute(); else onDualMute(!dualMuted); }}
                    a11y={mac.state.muted || dualMuted ? 'Unmute this server' : 'Mute this server. The other server keeps playing.'} />
                : <Toggle label="MUTE" on={mac.state.muted} onPress={toggleMacAudioMute} padH={10}
                    a11y={mac.state.muted ? 'Unmute' : 'Mute'} />}
            </View>
          )}

          {/* ★★★ 12-24 AUDIO SHAPING — the EQ, preamp, compressor / limiter, on a page of their own
              (Stuart: "so the audio menu doesnt become huge"). */}
          {SHAPING_OFFERED && (
            <BtnRow end>
              <Text style={[st.bwLabel, { flex: 1 }]}>AUDIO SHAPING{shapingTxt ? `  ·  ${shapingTxt}` : ''}</Text>
              <Btn label="OPEN ›" onPress={() => setShapingOpen(true)} />
            </BtnRow>
          )}
          {/* ★★ V12 two servers: THIS server's MUTE, at the TOP of the sheet (Stuart, 2026-10-30, iPhone: "when in dual server
              mode a mute button should be here for the in view server") — where the Mac has its MUTE beside VOLUME, so
              not on a Mac (it would be there twice). The other server's mute is on its card. ★ 12-03: on its own row now
              that REC has moved down to the recording group. */}
          {onDualMute && !mac.onMac && (
            <BtnRow end>
              <Btn label={dualMuted ? 'MUTED' : 'MUTE'} active={dualMuted} onPress={() => onDualMute(!dualMuted)} />
            </BtnRow>
          )}

          {/* ★★★ 103-2 THE RECORDER FIRST (Stuart 12-07: "the recorder needs to be top of the audio list on app and web client as
              those are controls that are needed fast and shouldnt require scrolling to get to them") — REC, VFO B's REC, the
              timers, REC BUFFER and RECORDINGS moved up together from below NFM AUDIO; the web's AUDIO card the same. */}
          {/* REC — every backend. ★ Right-aligned, with every other key in this sheet (Stuart, B12: REC sat alone on the left). */}
          <BtnRow end>
            {/* No pip (the mockup): REC is an action whose state the timer below reports. */}
            {vfoRec
              ? <Btn label="⏺ REC A" active={vfoRec.aAt != null} pip={false} onPress={vfoRec.onRecA} />
              : <Btn label="⏺ REC" active={recording} pip={false} onPress={onRec} />}
          </BtnRow>
          {/* ★★★ V12 PER-VFO RECORDING — VFO B's own REC, under A's; each records its VFO before the pan to one ear */}
          {vfoRec && (
            <BtnRow end>
              <Btn label="⏺ REC B" active={vfoRec.bAt != null} pip={false} onPress={vfoRec.onRecB} />
            </BtnRow>
          )}
          {vfoRec && (vfoRec.aAt != null || vfoRec.bAt != null) && (
            <View style={{ flexDirection: 'row', justifyContent: 'flex-end', gap: 8 }}>
              {vfoRec.aAt != null && <VfoRecClock label="A" startedAt={vfoRec.aAt} st={st} />}
              {vfoRec.bAt != null && <VfoRecClock label="B" startedAt={vfoRec.bAt} st={st} />}
            </View>
          )}
          {!vfoRec && recording && (
            // ★ Silver / black: the timer is a readout, so it sits in a window (text colour).
            <PopupWindow style={st.recTimer} metalStyle={st.recTimerWin}>
              <View style={st.recDot} />
              <Text style={st.recTime}>{fmtRecTime(recSeconds)}</Text>
            </PopupWindow>
          )}
          {/* ★★★ V12 PAGE: REC (and the buffer) record silence while PAGE runs — said, never pretended otherwise */}
          {pagingRecSilent && (
            <Text style={st.iqNote}>{PAGING_REC_SILENT}. {PAGING_REC_NOTE}</Text>
          )}
          {/* ★★ RECORD BUFFER (V12) — beside REC because it changes what REC does: Stuart, 2026-10-18, "a setting so a
              user knows why recordings are longer than they expected. Next to the record button". The note is his
              wording. Drawn as DE-EMPH's pick-one row, so it is right on every chassis without new styles. */}
          {onRecBuffer && (
            <View style={{ marginTop: 2 }}>
              <View style={st.bwRow}>
                <Text style={[st.bwLabel, { width: 88 }]}>REC BUFFER</Text>
                <NavRow><View style={st.keyWrapEnd}>
                {RECORD_BUFFER_CHOICES.map((v) => (
                  <Toggle key={v} label={v === 0 ? 'OFF' : `${v} s`} on={recBuffer === v} onPress={() => onRecBuffer(v)}
                    padH={10} marginLeft={6}
                    a11y={v === 0 ? 'Record buffer off' : `Record buffer ${v} seconds`} />
                ))}
                </View></NavRow>
              </View>
              <Text style={st.iqNote}>
                Record Buffer: when enabled, VibeSDR holds a live buffer of up to {recBuffer === 60 ? '60' : recBuffer === 30 ? '30' : '30 or 60'} seconds of audio, which can allow for recording of easily missed signals. This buffer is cleared on retune, so the previous station's audio is not included.
              </Text>
            </View>
          )}
          {onRecordings && (
            <BtnRow>
              <Btn label="RECORDINGS" full onPress={onRecordings} />
            </BtnRow>
          )}

          {/* Live signal — set the gate against what you can SEE (this sheet hides the meter bar). */}
          {!recordingOnly && liveSig ? (pt.metal ? (
            // ★ §10.3: the SIGNAL readout in a recessed window, lit in the text colour.
            <PopupWindow metalStyle={st.sigWin}>
              <Text style={st.sigWinLabel}>SIGNAL</Text>
              <Text style={st.sigWinVal}>{liveSig}</Text>
            </PopupWindow>
          ) : (
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, st.sqlLabel]}>SIGNAL</Text>
              <View style={{ flex: 1 }} />
              <Text style={[st.bwVal, { color: pt.gold.readout, fontWeight: '700' }]}>{liveSig}</Text>
            </View>
          )) : null}

          {/* OWRX server-side squelch (dB). Left = Off (open). Its NR is in the NOISE group below. */}
          {isOwrx && (<>
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, st.sqlLabel]}>SQUELCH</Text>
              {/* ★ Slider and label on the TRIMMED scale (raw + visualGain); the server gets raw. */}
              <NavSlider style={st.bwSlider}
                minimumValue={-130} maximumValue={-20} step={1}
                value={owrxSql <= -130 ? -130 : Math.max(-129, Math.min(-20, owrxSql + visualGain))}
                onValueChange={(v: number) => { const db = v <= -130 ? -150 : v - visualGain; setOwrxSql(db); onOwrxSquelch?.(db); }}
                minimumTrackTintColor={owrxSql > -130 ? pt.gold.fill : C.track}
                maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
              <Text style={st.bwVal}>{owrxSql <= -130 ? 'Off' : sqlDisp(owrxSql + visualGain)}</Text>
            </View>
            {/* ★ OpenWebRX's own auto squelch, one press: the server's squelch to the current level + 10 dB — as the
                   button on their page does. Press it on the noise. The slider above shows where it landed. */}
            {onOwrxSquelchAuto && (
              <NavRow>
                <View style={st.sqlAutoRow}>
                  <Btn label="AUTO SQUELCH" onPress={onOwrxSquelchAuto} />
                  <Text style={st.sqlAutoWhy}>Sets the squelch just above what you hear now. Press it on the noise.</Text>
                </View>
              </NavRow>
            )}
          </>)}

          {/* Local SDR: power-based squelch (dBFS). ★★ V12 VFO A/B round 3: one row per VFO while B is on. */}
          {onLocalSquelch && vfoRows ? (<>
            <View style={st.bwRow}>
              <VfoSqlLabel vfo="A" colour={vfoRows.colourA} muted={vfoRows.muteA} onMute={(on) => vfoRows.onMute('A', on)} dec={vfoRows.decA} />
              <SquelchControl level={liveM?.ab?.aLevel ?? liveM?.level ?? 0} raw={liveM?.ab?.aRaw} pos={liveM?.ab?.aSql ?? -1}
                              gate={liveM?.ab?.aGate} onDrag={vfoRows.onDragA ?? onSquelchDrag} onDragEnd={onSquelchDragEnd}
                              auto={sqlAuto} onAuto={onSqlAuto}
                              margin={sqlAutoMargin} onMargin={onSqlAutoMargin}
                              autoOk={sqlAutoOk} />
            </View>
            <View style={st.bwRow}>
              <VfoSqlLabel vfo="B" colour={vfoRows.colourB} muted={vfoRows.muteB} onMute={(on) => vfoRows.onMute('B', on)} dec={vfoRows.decB} />
              <SquelchControl level={liveM?.ab?.bLevel ?? 0} raw={liveM?.ab?.bRaw} pos={liveM?.ab?.bSql ?? -1}
                              gate={liveM?.ab?.bGate} onDrag={vfoRows.onDragB} onDragEnd={onSquelchDragEnd}
                              auto={vfoRows.autoB} onAuto={vfoRows.onAutoB}
                              margin={sqlAutoMargin} onMargin={onSqlAutoMargin}
                              autoOk={vfoRows.autoOkB} />
            </View>
            {vfoRows.onBalance && (<>
              <VfoBalanceRow balance={vfoRows.balance ?? 0} onBalance={vfoRows.onBalance}
                             colourA={vfoRows.colourA} colourB={vfoRows.colourB} />
              <Text style={st.iqNote}>
                Turn the louder VFO down — a broadcast station against an SSB contact. Slide towards the one you want to hear more of: the other is turned down (nothing is ever turned up), and all the way over plays that VFO on its own, in both ears. Works with VFO A/B STEREO on or off.
              </Text>
            </>)}
          </>) : onLocalSquelch ? (
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, st.sqlLabel]}>SQUELCH</Text>
              <SquelchControl level={liveM?.level ?? 0} raw={liveM?.raw} pos={liveM?.sql ?? -1}
                              gate={liveM?.gate} onDrag={onSquelchDrag} onDragEnd={onSquelchDragEnd}
                              auto={sqlAuto} onAuto={onSqlAuto}
                              margin={sqlAutoMargin} onMargin={onSqlAutoMargin}
                              autoOk={sqlAutoOk} />
            </View>
          ) : null}

          {/* Kiwi squelch — client-side dBFS gate (dBm threshold, −130 = Off). */}
          {onKiwiSquelch && (
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, st.sqlLabel]}>SQUELCH</Text>
              <SquelchControl level={liveM?.level ?? 0} raw={liveM?.raw} pos={liveM?.sql ?? -1}
                              gate={liveM?.gate} onDrag={onSquelchDrag} onDragEnd={onSquelchDragEnd}
                              auto={sqlAuto} onAuto={onSqlAuto}
                              margin={sqlAutoMargin} onMargin={onSqlAutoMargin}
                              autoOk={sqlAutoOk} />
            </View>
          )}

          {/* SNR Squelch — UberSDR audio gate (0–50 dB in our meter's units). */}
          {/* ★ b101 never on the VibeServer protocol (an Icom: the radio squelches, not us — this row would drive nothing) */}
          {!recordingOnly && !onLocalSquelch && !onKiwiSquelch && !isOwrx && !isLocal && (
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, st.sqlLabel]}>SQUELCH</Text>
              <SquelchControl level={liveM?.level ?? 0} raw={liveM?.raw} pos={liveM?.sql ?? -1}
                              gate={liveM?.gate} onDrag={onSquelchDrag} onDragEnd={onSquelchDragEnd}
                              auto={sqlAuto} onAuto={onSqlAuto}
                              margin={sqlAutoMargin} onMargin={onSqlAutoMargin}
                              autoOk={sqlAutoOk} />
            </View>
          )}

          {/* FM Squelch — only for fm/nfm. */}
          {!isOwrx && isFmMode && (
            <View style={st.bwRow}>
              <Text style={st.bwLabel}>FM SQL</Text>
              <NavSlider style={st.bwSlider}
                minimumValue={0} maximumValue={100} step={1}
                value={fmSquelch <= -999 ? 0 : Math.round((fmSquelch + 48) * 99 / 68 + 1)}
                onValueChange={(v: number) => {
                  const db = v === 0 ? -999 : -48 + (v - 1) * (68 / 99);
                  onFmSquelch?.(db);
                }}
                minimumTrackTintColor={fmSquelch > -999 ? pt.gold.fill : C.track}
                maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
              <Text style={st.bwVal}>{fmSquelch <= -999 ? 'Open' : `${fmSquelch.toFixed(1)}dB`}</Text>
            </View>
          )}

          {/* ★★ 12-03 THE NOISE GROUP (Stuart, of the web AUDIO card and "the same in the app": "NR/NB/AN need to be
              together"). In the status badges' order — NR · NB · AN — headed, and closed by a rule. Then, as on the
              web: which ear (binaural, VFO STEREO, two servers) · channel options · REC · outputs · broadcast FM. */}
          {/* ★★★ 12-12 a digital mode: no NOISE rows (held off — never a dead control), the note says why (the web's) */}
          {noiseGroup && !!digitalNote && <Text style={st.iqNote}>{digitalNote}</Text>}
          {noiseGroup && !digitalNote && (<>
          <SectionLabel label="NOISE" />
          {/* NR / NB (UberSDR client-side DSP) — first in the NOISE group. */}
          {uberDsp && (
            <BtnRow end>
              <Btn
                label={nrMode === 'serv' ? 'SERV' : 'NR'}
                active={nrMode !== 'off'}
                style={nrMode === 'serv' ? { borderColor: 'rgba(50,210,100,0.60)', backgroundColor: 'rgba(50,210,100,0.10)' } : undefined}
                onPress={cycleNr}
              />
              <Btn label="NB" active={nb} onPress={() => onNb?.(!nb)} />
            </BtnRow>
          )}
          {/* OWRX server-side NR (threshold dB): left = Off, slides up for more reduction. */}
          {isOwrx && (
            <View style={st.bwRow}>
              <Text style={st.bwLabel}>NR</Text>
              <NavSlider style={st.bwSlider}
                minimumValue={0} maximumValue={30} step={1}
                value={owrxNr}
                onValueChange={(v: number) => { setOwrxNr(v); onOwrxNr?.(v); }}
                minimumTrackTintColor={owrxNr > 0 ? pt.gold.fill : C.track}
                maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
              <Text style={st.bwVal}>{owrxNr <= 0 ? 'Off' : `${owrxNr}dB`}</Text>
            </View>
          )}

          {/* Local SDR audio noise reduction — strength slider, 0 = off … 100 % (the web's percent; stored as level = % ÷ 5, 103-2). */}
          {onLocalNR && (
            <View style={[st.bwRow, askDim]}>
              <Text style={st.bwLabel}>NR</Text>
              {dspB && <VfoDspTag vfo="A" colour={vfoRows!.colourA} />}
              {/* ★★ (Stuart 12-04: "only the slider needs to flash") the Adaptive NR hint outlines the SLIDER alone */}
              <View style={st.bwSlider}>
                <NavSlider style={{ flex: 1 }}
                  minimumValue={0} maximumValue={100} step={1}
                  value={Math.round(localNR * 5)}
                  onValueChange={(v: number) => onLocalNR?.(v / 5)}
                  minimumTrackTintColor={localNR > 0 ? pt.gold.fill : C.track}
                  maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                {onNrAuto && (
                  <Animated.View pointerEvents="none"
                    style={[StyleSheet.absoluteFill, { borderWidth: 2, borderRadius: 6, borderColor: pt.gold.fill,
                                                       margin: -3, opacity: nrFlash }]} />
                )}
              </View>
              <Text style={st.bwVal}>{localNR <= 0 ? 'Off' : `${Math.round(localNR * 5)}%`}</Text>
            </View>
          )}
          {/* ★★★ ADAPTIVE NR — beside the NR slider: the slider becomes the most NR you want; the server backs off from it
              while the station is strong and comes straight back to it when it fades into hiss. Lit = on.
              ★★★ NEVER LIT WHILE THE SLIDER IS OFF (Stuart 12-02): `nrAuto` stays the stored preference and lights again
              when the slider comes up; a press at Off flashes the slider and sends nothing. */}
          {onLocalNR && onNrAuto && (<>
            <BtnRow end>
              <Btn label="Adaptive NR" active={nrAuto && localNR > 0}
                   onPress={() => { if (localNR <= 0) { flashNr(); return; } onNrAuto(!nrAuto); }} />
            </BtnRow>
            <Text style={st.iqNote}>
              Adaptive NR: eases off on strong signals and rises as they fade — never past the slider.
            </Text>
          </>)}
          {/* ★★★ beta93 VFO B's own NR — writes only B (watch, id 1), shows only B's report */}
          {onLocalNR && dspB && (
            <View style={st.bwRow}>
              <Text style={st.bwLabel}>NR</Text>
              <VfoDspTag vfo="B" colour={vfoRows!.colourB} />
              <NavSlider style={st.bwSlider}
                minimumValue={0} maximumValue={100} step={1}
                value={Math.round(dspB.nrLevel * 5)}
                onValueChange={(v: number) => dspB.onNr(v / 5)}
                minimumTrackTintColor={dspB.nrLevel > 0 ? pt.gold.fill : C.track}
                maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
              <Text style={st.bwVal}>{dspB.nrLevel <= 0 ? 'Off' : `${Math.round(dspB.nrLevel * 5)}%`}</Text>
            </View>
          )}

          {/* ★ NOISE BLANKER — impulse noise on your own channel (lightning crackle, power-line
              hash, ignition, switch-mode supplies), every mode but broadcast FM, which has its own
              NB in the BCAST FM row further down. The web client has had this since the listener NB landed; the
              app did not (Stuart, 2026-09-15: "noise blanker missing"). Same word, same place. */}
          {onNbx && (
            <View style={[st.bwRow, askDim]}>
              <Text style={[st.bwLabel, { width: 78 }]}>NOISE BLANKER</Text>
              {dspB && dspB.onNbx && <VfoDspTag vfo="A" colour={vfoRows!.colourA} />}
              <View style={{ flex: 1 }} />
              <Toggle label={nbx ? 'ON' : 'OFF'} on={nbx} onPress={() => onNbx?.(!nbx)} />
            </View>
          )}
          {onNbx && dspB?.onNbx && (
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, { width: 78 }]}>NOISE BLANKER</Text>
              <VfoDspTag vfo="B" colour={vfoRows!.colourB} />
              <View style={{ flex: 1 }} />
              <Toggle label={dspB.nbx ? 'ON' : 'OFF'} on={!!dspB.nbx} onPress={() => dspB.onNbx?.(!dspB.nbx)} />
            </View>
          )}

          {/* Automatic notch (adaptive line enhancer) — on/off, all backends. */}
          {onNotch && (
            <View style={[st.bwRow, askDim]}>
              <Text style={[st.bwLabel, { width: 78 }]}>AUTO NOTCH</Text>
              {dspB && <VfoDspTag vfo="A" colour={vfoRows!.colourA} />}
              <View style={{ flex: 1 }} />
              <Toggle label={notchOn ? 'ON' : 'OFF'} on={notchOn} onPress={() => onNotch?.(!notchOn)} />
            </View>
          )}
          {onNotch && dspB && (
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, { width: 78 }]}>AUTO NOTCH</Text>
              <VfoDspTag vfo="B" colour={vfoRows!.colourB} />
              <View style={{ flex: 1 }} />
              <Toggle label={dspB.notch ? 'ON' : 'OFF'} on={dspB.notch} onPress={() => dspB.onNotch(!dspB.notch)} />
            </View>
          )}
          {/* ★★ b101 ELECTRIC NOTCH (Stuart 12-04) — beside AUTO NOTCH, as on the web: ON / OFF, then 50 · 60 (one lit). The
              listener's own, remembered on this device; stacks with AUTO NOTCH, NR and NB. */}
          {electricNotch && (
            <>
              <NavRow><View style={st.bwRow}>
                <Text style={[st.bwLabel, { width: 78 }]}>ELECTRIC NOTCH</Text>
                <View style={st.keyWrapEnd}>
                  <Toggle label={electricNotch.on ? 'ON' : 'OFF'} on={electricNotch.on} onPress={() => electricNotch.onToggle(!electricNotch.on)} padH={10} marginLeft={6} />
                  <Toggle label="50" on={electricNotch.hz === 50} onPress={() => electricNotch.onHz(50)} padH={10} marginLeft={12} a11y="Mains 50 hertz" />
                  <Toggle label="60" on={electricNotch.hz === 60} onPress={() => electricNotch.onHz(60)} padH={10} marginLeft={6} a11y="Mains 60 hertz" />
                </View>
              </View></NavRow>
              <Text style={st.iqNote}>{ELECTRIC_NOTCH_HELP}</Text>
            </>
          )}


          </>)}
          {noiseGroup && <View style={st.groupRule} />}

          {/* ★★ BINAURAL TUNING (V12) — opt-in: it changes what you hear. ONE switch, no style (Stuart on 476: "when
              on signal it presents in mono as it would before and then pan left and right based on signal and audio
              response when off tune"): on a signal the sound is untouched; off it, the sound leans toward the
              signal and, on SSB and CW, the passband spreads across the ears — both by how far off you are. The
              GUIDE / SPREAD row that sat here until 476 is gone. ★ Between two signals (483: "swirling them about")
              the lean gives way and each sits on its own side — native's CROWDED judgement (vibedsp/binaural.h). */}
          {onBinaural && (
            <View style={{ marginTop: 2 }}>
              <View style={st.bwRow}>
                <Text style={[st.bwLabel, { width: 'auto', flexShrink: 1 }]}>BINAURAL TUNING</Text>
                <View style={{ flex: 1 }} />
                <Toggle label={binaural ? 'ON' : 'OFF'} on={binaural} onPress={() => onBinaural(!binaural)}
                  a11y={binaural ? 'Binaural Tuning on. Tap to turn off.' : 'Binaural Tuning off. Tap to turn on.'} />
              </View>
              <Text style={st.iqNote}>
                For headphones. On a signal the sound is left just as it is. Tune off it and the sound leans towards the side the signal is on — right means tune up, left means tune down — and on SSB and CW what is in the passband also spreads across your ears, lower on the dial to the left, higher to the right. Between two signals, the lower stays left and the higher right.{(onBinauralAm || onBinauralIq) ? ` With ${onBinauralAm ? 'Binaural AM' : 'Binaural I/Q'} on as well, this places the signal while you tune and hands over to it once you are on the signal.` : ''}{onVfoStereo ? ' A second VFO on screen takes over (VFO A/B STEREO).' : ''}
              </Text>
            </View>
          )}

          {/* ★★ b101 BINAURAL AM / BINAURAL I/Q — made by the SERVER for this listener (VibeServer); drawn only in a mode
              the server lists (hwinfo `binaural`). Beside Binaural Tuning: the same question (which ear). LAYERS with it
              and VFO STEREO (binauralModes.ts lrLayer): Binaural Tuning while you tune, these once you are on the signal,
              VFO STEREO while a second VFO is on screen. */}
          {onBinauralAm && (
            <View style={{ marginTop: 2 }}>
              <View style={st.bwRow}>
                <Text style={[st.bwLabel, { width: 'auto', flexShrink: 1 }]}>BINAURAL AM</Text>
                <View style={{ flex: 1 }} />
                <Toggle label={binauralAm ? 'ON' : 'OFF'} on={binauralAm} onPress={() => onBinauralAm(!binauralAm)}
                  a11y={binauralAm ? 'Binaural AM on. Tap to turn off.' : 'Binaural AM off. Tap to turn on.'} />
              </View>
              <Text style={st.iqNote}>{BINAURAL_AM_HELP}</Text>
            </View>
          )}
          {onBinauralIq && (
            <View style={{ marginTop: 2 }}>
              <View style={st.bwRow}>
                <Text style={[st.bwLabel, { width: 'auto', flexShrink: 1 }]}>BINAURAL I/Q</Text>
                <View style={{ flex: 1 }} />
                <Toggle label={binauralIq ? 'ON' : 'OFF'} on={binauralIq} onPress={() => onBinauralIq(!binauralIq)}
                  a11y={binauralIq ? 'Binaural I/Q on. Tap to turn off.' : 'Binaural I/Q off. Tap to turn on.'} />
              </View>
              <Text style={st.iqNote}>{BINAURAL_IQ_HELP}</Text>
            </View>
          )}

          {/* ★★ VFO A/B STEREO (V12) — where the two VFOs sit in your head. Beside binaural, because it is the same
              question (which ear), and only while VFO B is on screen — then it takes over from the binaural switches,
              which come back when B goes (binauralModes.ts lrLayer). */}
          {onVfoStereo && (
            <View style={{ marginTop: 2 }}>
              <View style={st.bwRow}>
                <Text style={[st.bwLabel, { width: 120 }]} numberOfLines={1}>VFO A/B STEREO</Text>
                <View style={{ flex: 1 }} />
                <Toggle label={vfoStereo ? 'ON' : 'OFF'} on={vfoStereo} onPress={() => onVfoStereo(!vfoStereo)}
                  a11y={vfoStereo ? 'VFO stereo on. Tap to put both VFOs in both ears.' : 'VFO stereo off. Tap to put each VFO in its own ear.'} />
              </View>
              <Text style={st.iqNote}>
                With VFO A/B on (the frequency card): the lower frequency in your left ear, the higher in your right, crossing over smoothly if you tune one past the other. Off: both VFOs in both ears. A phone speaker or a mono headset plays both together either way. The BALANCE between them is under the two squelch rows.{onBinaural || onBinauralAm || onBinauralIq ? ' While VFO B is on screen this takes over from the binaural switches; they come back when B goes.' : ''}
              </Text>
              {/* ★★ 12-14 the web's #abMonoHint, its words */}
              {vfoMonoOut && <Text style={st.iqNote} accessibilityLiveRegion="polite">Mono output — both VFOs are mixed.</Text>}
            </View>
          )}

          {/* ★★ V12 TWO SERVERS — the same question as VFO STEREO (which ear), so it sits beside it. Only while two
              servers are playing (src/services/dualServer.ts). */}
          {onDualStereo && (
            <View style={{ marginTop: 2 }}>
              <View style={st.bwRow}>
                <Text style={[st.bwLabel, { width: 78 }]}>TWO SERVERS</Text>
                <View style={{ flex: 1 }} />
                <NavRow>
                  {/* ★ This server's mute is at the TOP (its own row; on a Mac, beside VOLUME) — not here as well. */}
                  <Toggle label={dualStereo ? 'STEREO' : 'MONO'} on={dualStereo} onPress={() => onDualStereo(!dualStereo)}
                    a11y={dualStereo ? 'Two servers in stereo. Tap to hear both in both ears.' : 'Two servers in mono. Tap to put each server in its own ear.'} />
                </NavRow>
              </View>
              <Text style={st.iqNote}>
                Stereo: the first server in your left ear, the second in your right, whichever is on screen. Mono: both in both ears. Each server is heard in mono either way. When one has nothing to play (muted, a map mode such as ADS-B, the band skimmer, or its stream has stopped), the other plays in both ears. MUTE at the top of this menu mutes only this server; the card under Servers has its own mute for the other. The card's balance bar sets the balance between them; all the way to one side plays that server in both ears.
              </Text>
            </View>
          )}

          {/* ★★★ b103 AUTO BANDWIDTH STYLE — how AUTO trades noise for fidelity (DEFAULT = b102's AUTO exactly). The web's row,
              same words: CLEANER (less noise, less clarity) · DEFAULT · FIDELITY (more treble, more noise). */}
          {autoStyle && (
            <>
              <NavRow><View style={st.bwRow}>
                {/* ★★ 12-14 the web's label and place (index.html #autoStyleRow: "AUTO BW · AM · SSB", after the binaural /
                    VFO A/B rows, before NFM AUDIO) — it was in the NOISE group, beside the notches */}
                <View style={{ width: 78 }}>
                  <Text style={st.bwLabel}>AUTO BW</Text>
                  <Text style={[st.bwLabel, { fontSize: 11, opacity: 0.7 }]}>AM · SSB</Text>
                </View>
                <View style={st.keyWrapEnd}>
                  <Toggle label="CLEANER"  on={autoStyle.v === 1} onPress={() => autoStyle.onSet(1)} padH={8} marginLeft={6} a11y="AUTO bandwidth cleaner: less noise, less clarity" />
                  <Toggle label="DEFAULT"  on={autoStyle.v === 0} onPress={() => autoStyle.onSet(0)} padH={8} marginLeft={6} a11y="AUTO bandwidth default" />
                  <Toggle label="FIDELITY" on={autoStyle.v === 2} onPress={() => autoStyle.onSet(2)} padH={8} marginLeft={6} a11y="AUTO bandwidth fidelity: more treble, more noise" />
                </View>
              </View></NavRow>
              <Text style={st.iqNote}>{AUTO_STYLE_HELP[autoStyle.v]}</Text>
            </>
          )}

          {/* ★★ V12 THE AM SYNC LINE (docs/v12/AM-SYNC.md) — the carrier lock and its offset, the width AUTO applied, a
              heterodyne notch — in the standard font (a menu, not a main control). ★ Its AM AUTO BW switch MOVED to the
              AUTO key by the passband sliders (mode sheet, §11), which serves every mode with an automatic width. */}
          {!!amSyncLine && (
            <View style={[st.bwRow, askDim]}>
              <Text style={[st.bwLabel, { width: 78 }]}>AM SYNC</Text>
              <Text style={[st.bwLabel, { flex: 1, width: undefined, opacity: 0.7, fontSize: 11 }]} accessibilityLiveRegion="none"
                    numberOfLines={1}>{amSyncLine}</Text>
            </View>
          )}

          {/* ★ NFM AUDIO — VOICE is how an NFM radio sounds (300 Hz-3 kHz: no CTCSS tone, softer
              hiss); RAW is the flat output for an external decoder that needs the low end. */}
          {onNfmVoice && (
            <View style={[st.bwRow, askDim]}>
              <Text style={[st.bwLabel, { width: 78 }]}>NFM AUDIO</Text>
              <View style={{ flex: 1 }} />
              <Toggle label={nfmVoice ? 'VOICE' : 'RAW'} on={nfmVoice} onPress={() => onNfmVoice?.(!nfmVoice)}
                a11y={nfmVoice ? 'NFM audio: voice filtered. Tap for raw.' : 'NFM audio: raw. Tap for voice filtered.'} />
            </View>
          )}


          {/* ★ UNCOMPRESSED AUDIO — only when the owner allowed the choice. Changing it reopens
              the audio socket, because the codec is a query parameter fixed at connect. */}
          {onRawAudio && (
            <View style={st.bwRow}>
              <Text style={[st.bwLabel, { width: 78 }]}>UNCOMP</Text>
              <View style={{ flex: 1 }} />
              <Toggle label={rawAudio ? 'ON' : 'OFF'} on={rawAudio} onPress={() => onRawAudio(!rawAudio)} />
            </View>
          )}

          {/* ★★★ RAW IQ OUT — a side channel of this session. See the note on the prop. */}
          {onIqOut && (
            <View style={{ marginTop: 6 }}>
              <NavRow>
              <View style={st.bwRow}>
                <Text style={[st.bwLabel, { width: 78 }]}>RAW IQ</Text>
                <View style={st.keyWrap}>
                  {(iqLocal ? [48000, 96000, 192000, 250000] : [48000]).map(r => (
                    <NavSlot key={r} radius={5} skip={!!iq?.on} onPress={() => { if (!iq?.on) setIqRate(r); }}>{
                    pt.metal ? (
                    <PopupKey key={r} label={`${r / 1000}k`} active={(iq?.rate ?? iqRate) === r} pip hitSlop={6}
                      height={28} fontSize={10} disabled={!!iq?.on && iq.rate !== r}
                      onPress={() => { if (!iq?.on) setIqRate(r); }} />
                  ) : (
                    <TouchableOpacity /* nav-registered: the NavSlot round it */ key={r} onPress={() => { if (!iq?.on) setIqRate(r); }} hitSlop={6}
                      style={{ paddingHorizontal: 8, paddingVertical: 3, borderRadius: 5, borderWidth: 1,
                               borderColor: (iq?.rate ?? iqRate) === r ? pt.gold.sel : C.muted, opacity: iq?.on && iq.rate !== r ? 0.35 : 1 }}>
                      <Text style={{ color: (iq?.rate ?? iqRate) === r ? pt.gold.sel : C.muted, fontFamily: 'Atkinson Hyperlegible', fontSize: 10 }}>{r / 1000}k</Text>
                    </TouchableOpacity>
                  )
                  }</NavSlot>
                  ))}
                </View>
                <Toggle label={iq?.on ? 'ON' : 'OFF'} on={!!iq?.on} onPress={() => onIqOut(!iq?.on, iqRate)} />
              </View>
              </NavRow>
              <Text selectable style={st.iqNote}>
                {iq?.on && !iq.public
                  ? `IQ out is on at ${(iq.rate ?? iqRate) / 1000} kHz. Connect your rtl_tcp app to ${iq.host}:${iq.port}. Tuning from that app moves this dial; audio here keeps playing.`
                  : iq?.on && iq.public
                  ? `IQ out is on at ${(iq.rate ?? 48000) / 1000} kHz. Open VibeIQ and enter the code ${iq.code}, then connect your rtl_tcp app to 127.0.0.1:1234.`
                  : 'Your channel as raw IQ, in rtl_tcp form, for a decoder this app does not carry — digital voice, say. 48 kHz covers every digital voice mode.'}
              </Text>
            </View>
          )}

          {/* ★ FM DE-EMPHASIS — ours, not the radio's. Order matches the web client: the broadcast-FM
              rows come last — de-emphasis, stereo, then the treatments. 50µs Europe/UK, 75µs Americas/Korea. Tau is in SECONDS on the
              wire, which is easy to get wrong — see the wire-units note. */}
          {onDeemph && (
            <NavRow><View style={[st.bwRow, askDim]}>
              <Text style={[st.bwLabel, { width: 78 }]}>DE-EMPH</Text>
              <View style={st.keyWrapEnd}>
              {([{ l: 'OFF', v: 0 }, { l: '50µs', v: 50e-6 }, { l: '75µs', v: 75e-6 }]).map((o) => (
                <Toggle key={o.l} label={o.l} on={deemph === o.v} onPress={() => onDeemph(o.v)} padH={10} marginLeft={6} />
              ))}
              </View>
            </View></NavRow>
          )}

          {/* ★ WFM STEREO — off forces mono, which is cleaner on a weak or noisy signal. */}
          {onStereo && (
            <View style={[st.bwRow, askDim]}>
              <Text style={[st.bwLabel, { width: 78 }]}>WFM STEREO</Text>
              <View style={{ flex: 1 }} />
              <Toggle label={stereo ? 'ON' : 'OFF'} on={stereo} onPress={() => onStereo(!stereo)} />
            </View>
          )}

          {/* ★★ THE BROADCAST-FM TREATMENTS, on one row because they are one subject: what the
              receiver is doing about a difficult FM signal. Compact labels — the phone has no room
              for four full-width rows, and a DXer reading them knows the initials.
              ★★★ 12-12 no NR key here any more: the NOISE REDUCTION slider runs G on FM stereo. */}
          {(onFmWspOff || onFmIms || onFmCeq || onFmNb || onFmAutoBw) && (
            <View style={[st.bwRow, askDim]}>
              {/* ★★ "BROADCAST FM", not "FM DSP" — and the row label is load-bearing. This sheet
                  ALREADY has NR and NB buttons a few rows up, and those are the app's OWN
                  client-side audio DSP; these are the RADIO's, they act only on broadcast FM, and
                  they are shared with every other listener on that receiver. Two controls sharing
                  a name and meaning different things is a trap, so the row says which family these
                  belong to. The names themselves match the web client deliberately: same product,
                  same words. */}
              <Text style={[st.bwLabel, { width: 78 }]}>BCAST FM</Text>
              {/* ★★ THE KEYS WRAP, they never overflow. Five keys + the label are wider than a phone's
                  row (and a narrow Mac window's): A-BW was cut off at the right edge (Stuart,
                  2026-10-01). Right-aligned like the single toggles above, a second line when short. */}
              <NavRow><View style={st.keyWrapEnd}>
              {([
                /* ★★★ 12-12 'NR' (wsp: the server's high-blend + high-cut) REMOVED, as from the web on 12-09 — the NR
                 *  slider above runs G on FM stereo (Stuart 12-12). Drawn ONLY as an off-switch, lit, while a server (an older
                 *  one, or an owner default) reports it ON — so nobody is left with it running and no key to stop it. */
                { l: 'NR',  on: true,            cb: onFmWspOff ? () => onFmWspOff() : undefined },
                { l: 'IMS', on: fmIms !== false, cb: onFmIms },
                { l: 'CEQ', on: fmCeq !== false, cb: onFmCeq },
                { l: 'NB',  on: fmNb !== false,  cb: onFmNb },
                /* ★ AUTO BW is SERVER-WIDE — it changes the demodulator for everybody, not this
                 *   listener's own processing like the four above. Same row because it is the same
                 *   family of FM treatments and the same words the web client uses. */
                { l: 'A-BW', on: fmAutoBw === true, cb: onFmAutoBw },
              ] as const).filter((o) => !!o.cb).map((o) => (
                <Toggle key={o.l} label={o.l} on={o.on} onPress={() => o.cb?.(!o.on)} padH={9} marginLeft={6} />
              ))}
              </View></NavRow>
            </View>
          )}

          {/* ── SERVER SIDE NR (DSP insert) — only when the server advertises
                 filters (UberSDR). Type selector + per-filter params. ── */}
          {dspFilters.length > 0 && (<>
            <SectionLabel label="SERVER SIDE NR" icon="nr" />
            <BtnRow>
              <Btn
                label={serverDspEnabled ? 'DISABLE SERVER NR' : 'ENABLE SERVER NR'}
                active={serverDspEnabled}
                full
                style={serverDspEnabled ? { borderColor: 'rgba(50,210,100,0.50)', backgroundColor: 'rgba(50,210,100,0.10)' } : undefined}
                onPress={() => onServerDsp?.(!serverDspEnabled)}
              />
            </BtnRow>
            {dspError != null && <Text style={st.dspError}>{dspError}</Text>}
            {serverDspEnabled && (
              <View style={st.subPanel}>
                <SubLabel label="DSP TYPE" />
                {/* ★ In a NavRow (controller audit group C): SegBtns outside one never registered. */}
                <NavRow><View style={[st.btnRow, { paddingTop: 2, paddingBottom: 0 }]}>
                  {dspFilters.map((f: DspFilterDesc) => (
                    <SegBtn key={f.name} label={f.name.toUpperCase()}
                            active={serverDspFilter === f.name}
                            onPress={() => onServerDspFilter?.(f.name)} />
                  ))}
                </View></NavRow>
                {(dspFilters.find((f: DspFilterDesc) => f.name === serverDspFilter)?.params ?? [])
                  .filter((p: DspParamDesc) => p.runtime_safe !== false)
                  .map((p: DspParamDesc) => {
                    const val = serverDspParams[p.name] ?? p.default ?? '';
                    if ((p.type ?? 'float').toLowerCase() === 'bool') {
                      return (
                        <BtnRow key={p.name}>
                          <Btn label={fmtParamName(p.name)} active={val === 'true'} full
                               onPress={() => onServerDspParam?.(p.name, val === 'true' ? 'false' : 'true')} />
                        </BtnRow>
                      );
                    }
                    const min = parseFloat(p.min ?? ''), max = parseFloat(p.max ?? '');
                    if (!Number.isFinite(min) || !Number.isFinite(max) || max <= min) return null;
                    const step = dspStep(min, max);
                    const num  = Number.isFinite(parseFloat(val)) ? parseFloat(val) : min;
                    return (
                      <View key={p.name} style={st.bwRow}>
                        <Text style={st.bwLabel} numberOfLines={1}>{fmtParamName(p.name)}</Text>
                        <NavSlider style={st.bwSlider}
                          minimumValue={min} maximumValue={max} step={step}
                          value={Math.max(min, Math.min(max, num))}
                          onValueChange={(v: number) => onServerDspParam?.(p.name, fmtDspVal(v, step))}
                          minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track}
                          thumbTintColor={pt.gold.thumb} />
                        <Text style={st.bwVal}>{fmtDspVal(num, step)}</Text>
                      </View>
                    );
                  })}
              </View>
            )}
          </>)}
        </>)}

                </NavCtx.Provider>
        </ScrollView>

        {pt.metal ? (
          <PopupKey label="CLOSE" onPress={onClose} height={32} style={{ alignSelf: 'center', width: 110, marginTop: 14 }} />
        ) : (
        <TouchableOpacity /* nav-skip: CLOSE — Back closes the sheet */ style={[st.closeBtn, { borderColor: pt.ink.keyBorder }]} onPress={onClose}>
          <Text style={[st.closeBtnText, { fontFamily: t.font, color: pt.gold.close }]}>CLOSE</Text>
        </TouchableOpacity>
        )}
      </Animated.View>
      </SheetRise></RotateSheet>
    </Modal>
  );
}

const makeSt = (pt: PopupTokens) => { const C = audioC(pt); return StyleSheet.create({
  backdrop:   { flex: 1 },
  sheet: {
    backgroundColor: SHEET_BG,
    borderTopWidth: 1, borderRadius: 14,
    padding: 16, paddingBottom: 40,
  },
  sheetLabel: { textAlign: 'center', fontSize: 10, letterSpacing: 3, marginBottom: 12 },
  titleRow: { flexDirection: 'row', alignItems: 'center', justifyContent: 'center', gap: 7, marginBottom: 12, minHeight: 30 },
  titleClose: { position: 'absolute', right: 0, top: 0, bottom: 0, justifyContent: 'center' },
  sectionRow: { flexDirection: 'row', alignItems: 'center', gap: 8 },
  // ★ flexShrink: in a short (landscape) sheet the LIST gives up height, never the title or CLOSE.
  scroll:     { maxHeight: 420, flexShrink: 1 },

  // ★ 12-03 closes the NOISE group — the section bar's own rule, without a heading.
  groupRule: onMetal(pt, { borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: C.divider, marginTop: 8, marginBottom: 2 },
                     { borderTopColor: pt.rule }),
  sectionBar: onMetal(pt, {
    borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: C.divider,
    paddingTop: 12, paddingBottom: 6, marginTop: 6,
  }, { borderTopColor: pt.rule }),
  sectionLabel: onMetal(pt, {
    color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 12,
    fontWeight: 'bold', letterSpacing: 2,
  }, { ...engraveText(pt), fontSize: 11, letterSpacing: 2.2 }),

  btnFocused:    { borderColor: pt.ink.focus, borderWidth: 2 },
  // The bar has no border of its own, so focus is a ring drawn around it rather than a
  // thickened edge — and it must be visible, since without it you cannot tell the arrows
  // are about to move the squelch rather than the focus.
  sqlBarFocused: { borderWidth: 2, borderColor: pt.ink.focus, borderRadius: 6, margin: -2 },
  btnRow:  { flexDirection: 'row', flexWrap: 'wrap', gap: 6, paddingVertical: 4 },
  btnRowEnd: { justifyContent: 'flex-end' },
  btn: {
    backgroundColor: C.btnBg, borderWidth: 1, borderColor: C.border,
    borderRadius: 5, paddingHorizontal: 16, paddingVertical: 11,
    alignItems: 'center', justifyContent: 'center',
  },
  btnActive:     { backgroundColor: C.active, borderColor: pt.gold.selBorder },
  btnFull:       { flex: 1, alignSelf: 'stretch' },
  btnText:       { color: C.muted, fontFamily: 'Atkinson Hyperlegible', fontSize: 15, fontWeight: 'bold', letterSpacing: 0.5 },
  btnTextActive: { color: pt.gold.sel },

  bwRow:    { flexDirection: 'row', alignItems: 'center', gap: 6, paddingVertical: 2 },
  // ★ A row of keys after a label: takes the rest of the row and WRAPS rather than overflow it.
  keyWrap:    { flex: 1, flexDirection: 'row', flexWrap: 'wrap', gap: 6 },
  keyWrapEnd: { flex: 1, flexDirection: 'row', flexWrap: 'wrap', justifyContent: 'flex-end', rowGap: 6 },
  bwLabel:  onMetal(pt, { color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, letterSpacing: 1, width: 32 }, { ...engraveText(pt), fontSize: 10, letterSpacing: 1.4 }),
  bwSlider: { flex: 1, height: 32 },
  bwVal:    onMetal(pt, { color: pt.gold.value, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, minWidth: 68, textAlign: 'right' }, { ...engraveText(pt, pt.value), fontWeight: '700' }),
  // The squelch meter IS the control, so it gets a slider's worth of height and touch target —
  // it replaced the slider rather than sitting under it.
  // 40 tall: a 22px ball on top, its needle dropping through the 14px bar parked at the bottom.
  // The ball has to sit ABOVE the bar or your finger covers the very signal you're aiming at.
  // marginTop buys the ball its own air: it overhangs the top of the bar, and without this it
  // collides with whatever row sits above (AUTO NOTCH).
  sqlBarWrap:  { height: 40, marginTop: 8, position: 'relative', justifyContent: 'flex-end' },
  // "SQUELCH" needs more than the 32pt the short labels use, or it wraps to "SQUE / LCH".
  sqlLabel:    { width: 62 },
  // Sets the expectation that a gate sitting ON the noise will chatter a little — otherwise that
  // reads as a bug rather than as physics.
  sqlHint:     onMetal(pt, { color: pt.metal ? 'rgba(255,255,255,0.45)' : pt.ink.textFaint, fontFamily: 'Atkinson Hyperlegible',
                 fontSize: 10, lineHeight: 13, paddingTop: 4, paddingBottom: 2 }, engraveText(pt, pt.note)),
  sqlBarTrack: { height: 14, borderRadius: 7, backgroundColor: 'rgba(255,255,255,0.15)',
                 overflow: 'hidden' },
  sqlBarFill:  { position: 'absolute', left: 0, top: 0, bottom: 0 },
  // Needle + ball live OUTSIDE the track: the track clips its fill, and both must overhang it.
  sqlNeedle:   { position: 'absolute', top: 11, bottom: 0, width: 2, marginLeft: -1,
                 backgroundColor: '#3ddc84' },
  sqlBall:     { position: 'absolute', top: 0, width: 22, height: 22, borderRadius: 11,
                 marginLeft: -11, backgroundColor: '#3ddc84',
                 borderWidth: 2, borderColor: 'rgba(0,0,0,0.55)' },
  // ── Auto squelch ─────────────────────────────────────────────────────────────────────────────
  // ★ Faded, not hidden — the signal is still what you watch. 0.55 keeps the fill readable while
  //   saying clearly that the threshold is not yours at the moment.
  sqlBarAuto:  { opacity: 0.55 },
  // ★ RED, and it runs the full height of the bar: the same indicator the main signal meter uses
  //   for an automatic threshold, so the two screens read as one thing.
  sqlNeedleAuto: { top: 0, width: 2, backgroundColor: '#ff4b4b' },
  sqlAutoOverlay: { position: 'absolute', left: 0, right: 0, bottom: 0, height: 14,
                    alignItems: 'center', justifyContent: 'center' },
  sqlAutoOverlayTxt: onMetal(pt, { color: pt.ink.textSoft, fontFamily: 'Atkinson Hyperlegible',
                       fontSize: 9, letterSpacing: 1.2 }, { ...engraveText(pt, pt.note), position: 'absolute', top: 0, left: 0, right: 0, textAlign: 'center' }),
  sqlAutoRow:  { flexDirection: 'row', alignItems: 'center', gap: 8, paddingTop: 6 },
  // ★ The reason a disabled toggle is disabled, beside it — never a switch that silently does
  //   nothing. Wraps, because the sentence matters more than the row height.
  sqlAutoWhy:  onMetal(pt, { color: pt.ink.textFaint, fontFamily: 'Atkinson Hyperlegible',
                 fontSize: 10, lineHeight: 13, flex: 1 }, engraveText(pt, pt.note)),
  sqlAutoMarginRow: { flexDirection: 'row', alignItems: 'center', paddingTop: 2 },
  sqlAutoMarginCap: onMetal(pt, { color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 10,
                      letterSpacing: 1, width: 84 }, engraveText(pt)),

  subPanel: onMetal(pt, {
    backgroundColor: 'rgba(255,255,255,0.04)', borderRadius: 6,
    borderWidth: StyleSheet.hairlineWidth, borderColor: C.divider,
    padding: 10, marginBottom: 4,
  }, { backgroundColor: 'transparent', borderColor: pt.rule }),
  subLabel: onMetal(pt, { color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 12, letterSpacing: 1, paddingTop: 8, paddingBottom: 3 }, engraveText(pt)),

  recTimer: { flexDirection: 'row', alignItems: 'center', gap: 8, paddingVertical: 4 },
  recDot:   { width: 8, height: 8, borderRadius: 4, backgroundColor: '#cc2222' },
  recTime:  onMetal(pt, { color: pt.gold.readout, fontFamily: 'Atkinson Hyperlegible', fontSize: 13 }, { fontWeight: '700' }),
  // ★ An error is the `bad` meaning: red, or white BOLD on red text (decoderTokens meaningsFor).
  dspError: onMetal(pt, { color: pt.ink.m.bad, fontWeight: pt.ink.m.badBold ? '700' : '400', fontFamily: 'Atkinson Hyperlegible', fontSize: 13, paddingBottom: 6 }, { color: pt.danger, fontWeight: '400' }),

  closeBtn: {
    marginTop: 14, alignSelf: 'center', borderWidth: 1,
    borderRadius: 3, paddingVertical: 7, paddingHorizontal: 24,
  },
  closeBtnText: { fontSize: 11 },
  sheetLabelMetal: onMetal(pt, {}, { ...engraveText(pt), fontSize: 11, letterSpacing: 2.2, fontWeight: '700' }),
  recTimerWin: { paddingHorizontal: 10, paddingVertical: 6, marginVertical: 4 },
  sigWin: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', paddingHorizontal: 10, paddingVertical: 6, marginVertical: 4 },
  sigWinLabel: { color: pt.winDim, fontFamily: 'Atkinson Hyperlegible', fontSize: 10, letterSpacing: 1.4 },
  sigWinVal: { color: pt.readout, fontFamily: 'Atkinson Hyperlegible', fontSize: 13, fontWeight: '700', textShadowColor: pt.readoutGlow, textShadowRadius: 5, textShadowOffset: { width: 0, height: 0 } },
  iqNote: onMetal(pt, { color: pt.metal ? C.muted : pt.ink.textSoft, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, lineHeight: 15, marginTop: 4 }, engraveText(pt, pt.note)),
  fBox: { height: 24, justifyContent: 'center' },
  fSlot: { position: 'absolute', left: 0, right: 0, top: 9, height: 6, borderRadius: 3 },
  fSlotLip: { position: 'absolute', left: 3, right: 3, top: 15, height: 1 },
  fFill: { position: 'absolute', left: 1, top: 10, height: 4, borderRadius: 2, shadowOpacity: 1, shadowRadius: 3, shadowOffset: { width: 0, height: 0 } },
  fAutoLine: { position: 'absolute', top: 2, bottom: 2, width: 2, marginLeft: -1, backgroundColor: '#ff4b4b' },
  fCap: { position: 'absolute', top: 3, width: 20, height: 18, marginLeft: -10, borderRadius: 4, borderWidth: 1, overflow: 'hidden', shadowColor: '#000', shadowOpacity: 0.6, shadowRadius: 1, shadowOffset: { width: 0, height: 2 }, elevation: 2 },
  fCapTop: { position: 'absolute', left: 0, right: 0, top: 0, height: '45%' },
  fCapBot: { position: 'absolute', left: 0, right: 0, bottom: 0, height: '30%' },
  fCapHi: { position: 'absolute', left: 1, right: 1, top: 0, height: 1 },
  fCapLine: { position: 'absolute', left: 8, top: 3, bottom: 3, width: 2, shadowOpacity: 1, shadowRadius: 2, shadowOffset: { width: 0, height: 0 } },
}); };
