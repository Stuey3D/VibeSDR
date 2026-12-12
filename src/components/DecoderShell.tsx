/**
 * DecoderShell — the ONE frame every box over the waterfall renders inside (brief §10.1, §10.2).
 *
 * ★★ WHY IT EXISTS: each panel carried its own copy of the frame, and the copies drifted.
 *   DecoderPanel's title was 10 pt at .65 while DAB's and RDS's were 11 pt at .86; its muted text
 *   was .38 where theirs was .60; DAB padded its header 10/7 where the others used 12/8; and
 *   DecoderPanel took `theme.font`, which would have leaked Nixie One into RTTY text. The majority
 *   values won (title 11 pt / .86, padding 12 / 8) and live here, once.
 *
 * What it owns: the floating wrap, the frame (border, radius, shadow, tint / plate, blur), the
 * header row, the title, the header keys, the body's recessed window on metal, and the colour
 * TOKENS the bodies use (src/constants/decoderTokens.ts, resolved from the live faceplate).
 * What it does NOT own: the bodies. A DAB station list and a spots table share nothing but the
 * frame and the palette, and forcing them into one layout would be the drift in reverse.
 *
 * ★★★ TRANSPARENCY EFFECTS (§10.2, widened 2026-09-30 from the boxes' own Transparent / Solid row to
 *   ONE app-wide switch) — and where the per-panel tints finally unify. They used to be DecoderPanel
 *   0.95, DAB 0.94 + blur 24, RDS 0.72 + blur 35 (BIG 0.62): every one had a measured reason, and
 *   every reason was a readability / see-through trade made ONCE, for everybody. The setting hands
 *   that trade to the user (and, until they choose, to low-end detection), so:
 *     • ON  = "today's glass" — the RDS panel's 0.72 (BIG 0.62), iOS blur 35 under SMALL, on the
 *       default chassis; the same glass without blur on silver / black.
 *     • OFF = that glass made OPAQUE on default (today's colour composited over black, alpha 1.0
 *       exactly, no BlurView, no tint layer); brushed metal + recessed window on silver / black.
 *   ★ Why not keep each panel's own tint under ON: then DAB (0.94) and the decoders (0.95) would
 *     look nearly identical in both settings — a control whose every use is a no-op on two of the
 *     three boxes (AGENTS.md). DAB's measured complaint (0.72 unreadable over a hot 11A on the
 *     Xcover, 2026-09-08) is exactly the case OFF now answers, and its subtitle says so.
 *   ★★★ OFF = OPAQUE PANELS OVER A LIVE, UNDIMMED WATERFALL (Stuart): alpha 1.0 exactly (not the old
 *     0.95), the colour on the box itself (one layer, no tint child), no BlurView, and NO DROP
 *     SHADOW — the 14 pt blurred shadow is a blend over the live spectrum. (On the glass it was
 *     worse than it looked: iOS RN precomputes a shadowPath only for a view whose OWN background is
 *     > 0.999 alpha — RCTViewComponentView "Stage 1. Shadow Path" — so the glass box's shadow was
 *     drawn per pixel, offscreen, every frame the waterfall moved.) The border stays.
 *
 * ★ MEANING COLOURS ARE NOT TOKENS OF THE LOOK. good / warn / bad (and MER pink, SNR green, the
 *   selected station) never follow a colour setting: a red-text user must still see good from bad
 *   (§10.2 TRAP). Text takes the TEXT colour and keys the CONTROLS colour (Stuart, 2026-10-12).
 * ★ PERFORMANCE: tokens and every style sheet built from them are memoised per setting (below), so
 *   a spectrum frame re-renders nothing here; the metal plate is ChassisPlate's cached canvas,
 *   redrawn only when the box changes size; there is no BlurView at all on silver / black, and none
 *   anywhere with Transparency OFF.
 */

import React, { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import {
  Animated, Platform, Pressable, ScrollView, StyleSheet, Text, TouchableOpacity, View,
  type PressableProps, type StyleProp, type TextStyle, type ViewStyle,
} from 'react-native';
import Reanimated, { useAnimatedStyle } from 'react-native-reanimated';
import { BlurView } from 'expo-blur';
import { Fonts } from '../constants/theme';
import { useFaceplate } from '../contexts/FaceplateContext';
import { decoderTokensFor, type DecoderTokens } from '../constants/decoderTokens';
import { NO_DROP_SHADOW, type Transparency } from '../constants/faceplate';
import ChassisPlate from './ChassisPlate';
import { popupPlate } from './PopupShell';
import { useDomeKey, DOME_TRAVEL } from './DomeKey';
import { CAP_SHEEN } from '../constants/capSheen';
import type { HalfOpenSplit } from '../utils/duoGeometry';
import { cornerClearRight, shellPlacement } from '../utils/decoderShellLayout';
import { DECODER_BOX_Z, type ChipRect } from '../utils/serversChipCollapse';

export type { DecoderTokens } from '../constants/decoderTokens';

/** ★ Pinned Atkinson Hyperlegible — see Fonts.decoder. Never the display style (§10.2: no Nixie
 *  One, tubes, dot matrix or segments, not even in RTTY / CW text). */
export const DECODER_FONT = Fonts.decoder;

/** The box's corner radius (the plate's too). */
const RADIUS = 14;

// ── Tokens ────────────────────────────────────────────────────────────────────

/**
 * ★ A surface override for a box that is NOT a DecoderShell but borrows its chrome — the local
 * hardware sheet, an opaque settings sheet whose title and close key are the shell's. It is always
 * dark, so it must resolve the GLASS text tokens (transparency="on"): the OFF metal header's
 * engraved dark title would vanish on it. It draws its own background, so this changes only text.
 * Row 10 (PopupShell) is where that sheet takes the chassis properly.
 */
const TransparencyOverride = createContext<Transparency | null>(null);
export function DecoderSurface({ transparency, children }: { transparency: Transparency; children: React.ReactNode }) {
  return <TransparencyOverride.Provider value={transparency}>{children}</TransparencyOverride.Provider>;
}

/** The tokens every decoder body reads — live: they follow the chassis, the controls colour (keys,
 *  frame), the TEXT colour (every piece of text; resolved, so neon under Nixie) and TRANSPARENCY
 *  EFFECTS (the effective value: the user's choice, or the device's default until they make one).
 *  Components never hold their own palette. ★ Stuart, 2026-10-12 — see decoderTokens.ts. */
export function useDecoderTokens(): DecoderTokens {
  const fp = useFaceplate();
  const override = useContext(TransparencyOverride);
  return decoderTokensFor(fp.settings.chassis, fp.controls.rgb, override ?? fp.settings.transparency, fp.text.rgb);
}

const styleCache = new WeakMap<(tk: DecoderTokens) => unknown, WeakMap<DecoderTokens, unknown>>();

/**
 * ★★ A panel's style sheet, built from the LIVE tokens — once per setting, then shared. Panels used
 * to build theirs at module load from a palette read once (`decoderTokensFor()` at import), so a
 * chassis change reached the frame and not the text inside it. `make` must be a module-level
 * function (it is the cache key); the result is cached per token object, and token objects are
 * themselves memoised per setting, so this is a lookup on every render but a build only when a
 * setting changes.
 */
export function useDecoderStyles<S>(make: (tk: DecoderTokens) => S): S {
  const tk = useDecoderTokens();
  let per = styleCache.get(make) as WeakMap<DecoderTokens, S> | undefined;
  if (!per) { per = new WeakMap(); styleCache.set(make, per as WeakMap<DecoderTokens, unknown>); }
  let s = per.get(tk);
  if (!s) { s = make(tk); per.set(tk, s); }
  return s;
}

/** Engraved header text on metal (§10.3): the lip as a hard 1 pt text shadow. Null elsewhere. */
export function engraveStyle(tk: DecoderTokens): TextStyle | null {
  return tk.engrave
    ? { textShadowColor: tk.engrave.color, textShadowOffset: { width: 0, height: tk.engrave.dy }, textShadowRadius: 0 }
    : null;
}

// ── Frame ─────────────────────────────────────────────────────────────────────

export interface DecoderShellProps {
  /** Distance from the bottom of the screen (the deck's top + a gap). */
  bottom:      number;
  /** ★ The content's width, not a guess — each panel states why its number is what it is. */
  maxWidth:    number;
  maxHeight?:  number;
  /** BIG mode: the glass is thinner (0.62) and never blurred — see decoderTokens. (OFF: the same
   *  opaque colour as SMALL.) */
  tall?:       boolean;
  /** Replaces the border colour — the keyboard-focus ring. */
  borderColor?: string;
  /** Extra style on the outer wrap — DecoderPanel animates its opacity and slide here. */
  wrapStyle?:  any;
  onTouchStart?: () => void;
  /** ★★★ The LOWER panel's content when the box is split either side of a fold (useDecoderSplit; half-open BIG on the
   *  iPhone Duo). Ignored everywhere else — the children are the whole box, as they always were. */
  lower?:      React.ReactNode;
  /** ★ False while the box is on screen but not SHOWN (DecoderPanel stays mounted, faded out, when no decoder runs):
   *  it then reports no rect to the Servers button (BoxRectsContext). Default true. */
  shown?:      boolean;
  children:    React.ReactNode;
}

/**
 * ★★ WHAT A DECODER BOX KEEPS ITS RIGHT EDGE CLEAR OF (iPhone Duo, Stuart 2026-11-25: "the decoder box needs to shrink
 * to the left so that it clears the system status"). SDRScreen provides the system's corner rects (the camera, the
 * status column) plus the right-hand edge tabs, in window coordinates; a box whose rows reach one ends its right edge
 * 8 pt left of it — off-centre, by design ("it means it will be off centre but should work"). Empty everywhere else.
 */
export const DecoderAvoidContext = createContext<{ rects: { x: number; y: number; w: number; h: number }[]; windowW: number;
  /** ★★ The edge-tab gutters, left and right (decoderShellLayout ShellAvoid.gutter; edgeChipGeometry edgeTabGutter). */
  gutter?: { left: number; right: number };
  /** ★★ iPhone Duo half-open: the box's whole frame (window coordinates) — beside the deck in the bottom half, never
   *  above the fold. Absent everywhere else. */
  frame?: { left: number; right: number; bottom: number; maxHeight: number;
            /** ★★★ BIG as TWO PANELS in the left column, either side of the fold (duoGeometry halfOpenSplit; Stuart:
             *  "treat the decoder box as 2 halves"). `windowH` turns its window y into the wrap's `bottom`. */
            split?: HalfOpenSplit & { windowH: number } } }>(
  { rects: [], windowW: 0 });

/** The frame's border, top + bottom: a panel's inner height is its span minus this. */
const FRAME_BORDER = 2;

/**
 * ★★★ THE TWO-PANEL BOX (iPhone Duo half-open, BIG). Non-null only where the screen offers the split — and then a
 * panel in BIG lays itself out as an UPPER part (DecoderShell's children: the header and the summary) and a LOWER
 * part (the `lower` prop: the list, the log). The heights are the panels' INSIDE heights (the frame's border taken
 * off); `width` is the inside width both share, so text laid out in one wraps exactly as in the other (flow).
 * Everywhere else null, and every panel renders exactly as it always did.
 */
export function useDecoderSplit(): { upperH: number; lowerH: number; width: number } | null {
  const sp = useContext(DecoderAvoidContext).frame?.split;
  if (!sp) return null;
  return { upperH: sp.upper.bottom - sp.upper.top - FRAME_BORDER, lowerH: sp.lower.bottom - sp.lower.top - FRAME_BORDER,
           width: sp.x1 - sp.x0 - FRAME_BORDER };
}

/**
 * ★★ WHERE THE BOXES ARE, for the Servers button (SDRScreen: it tucks into an edge tab when a box would cover it —
 * Stuart, 2026-11-25, serversChipCollapse.ts). Each box reports its frame's rect(s) in window coordinates — one, or two
 * for a split box — and null when it goes or is not shown. Absent (null) = nobody is listening; nothing is measured.
 */
export const BoxRectsContext = createContext<((id: number, rects: ChipRect[] | null) => void) | null>(null);
let nextBoxId = 1;
function useBoxReport(shown: boolean, count: number) {
  const report = useContext(BoxRectsContext);
  const id = useRef(0);
  if (!id.current) id.current = nextBoxId++;
  const upper = useRef<View>(null), lowerRef = useRef<View>(null);
  const rects = useRef<(ChipRect | null)[]>([null, null]);
  const live = useRef({ shown, count });
  live.current = { shown, count };
  const send = useCallback(() => {
    if (!report) return;
    const { shown: sh, count: n } = live.current;
    const out = sh ? rects.current.slice(0, n).filter((r): r is ChipRect => !!r) : [];
    report(id.current, out.length ? out : null);
  }, [report]);
  const measure = useCallback((i: number) => {
    if (!report) return;
    const v = (i === 0 ? upper : lowerRef).current as any;
    v?.measureInWindow?.((x: number, y: number, w: number, h: number) => {
      rects.current[i] = w > 0 && h > 0 ? { x, y, w, h } : null;
      send();
    });
  }, [report, send]);
  useEffect(() => { send(); }, [shown, count, send]);
  useEffect(() => () => { report?.(id.current, null); }, [report]);
  const onUpper = useCallback(() => measure(0), [measure]);
  const onLower = useCallback(() => measure(1), [measure]);
  return { upper, lowerRef, onUpper, onLower };
}

export function DecoderShell({ bottom, maxWidth, maxHeight, tall = false, borderColor,
  wrapStyle, onTouchStart, lower, shown = true, children }: DecoderShellProps) {
  const avoid = useContext(DecoderAvoidContext);
  const [rows, setRows] = useState<{ y: number; h: number } | null>(null);
  const clearRight = rows ? cornerClearRight(avoid.rects, avoid.windowW, rows, maxWidth, avoid.gutter) : 8;
  const place = shellPlacement(avoid, { tall, bottom, maxWidth, maxHeight, clearRight });
  const hasLower = place.kind === 'split' && lower != null && lower !== false;
  const box = useBoxReport(shown, hasLower ? 2 : 1);
  if (place.kind === 'split') {
    /* ★★★ HALF-OPEN BIG: two frames, NOTHING on the crease — the waterfall shows through the gap. The upper one is
     *  anchored just above the fold and grows up to the top (as tall as its content asks); the lower one sits on the
     *  bottom edge and grows up to the fold. Each is the full faceplate frame, so they read as one box in two halves. */
    return (<>
      <Animated.View style={[sh.wrap, place.upper.wrap, wrapStyle]} pointerEvents="box-none" onLayout={box.onUpper}>
        <ShellFrame tall borderColor={borderColor} maxHeight={place.upper.maxHeight}
                    frameRef={box.upper} onFrameLayout={box.onUpper}
                    onTouchStart={onTouchStart}>{children}</ShellFrame>
      </Animated.View>
      {hasLower && (
        <Animated.View style={[sh.wrap, place.lower.wrap, wrapStyle]} pointerEvents="box-none" onLayout={box.onLower}>
          <ShellFrame tall borderColor={borderColor} maxHeight={place.lower.maxHeight}
                      frameRef={box.lowerRef} onFrameLayout={box.onLower}
                      onTouchStart={onTouchStart}>{lower}</ShellFrame>
        </Animated.View>
      )}
    </>);
  }
  return (
    /* ★ box-none: the wrap spans the screen's width so it can centre the box; without this its
       empty sides ate taps meant for the waterfall on anything wider than the box. */
    <Animated.View style={[sh.wrap, place.wrap, wrapStyle]} pointerEvents="box-none"
      onLayout={(e) => { const { y, height } = e.nativeEvent.layout; setRows((p) => (p && p.y === y && p.h === height ? p : { y, h: height })); box.onUpper(); }}>
      <ShellFrame tall={tall} borderColor={borderColor} onTouchStart={onTouchStart}
                  frameRef={box.upper} onFrameLayout={box.onUpper}
                  maxWidth={place.maxWidth} maxHeight={place.maxHeight}>
        {children}
      </ShellFrame>
    </Animated.View>
  );
}

/** The frame itself — border, radius, shadow, glass / plate — drawn once per panel (twice for a split box). */
function ShellFrame({ tall, borderColor, maxWidth, maxHeight, onTouchStart, frameRef, onFrameLayout, children }: {
  tall: boolean; borderColor?: string; maxWidth?: number; maxHeight?: number; onTouchStart?: () => void;
  /** The frame itself, measured for BoxRectsContext (the wrap spans the width; the frame is the box). */
  frameRef?: React.Ref<View>; onFrameLayout?: () => void;
  children: React.ReactNode;
}) {
  const tk = useDecoderTokens();
  /* ★★ NO CORNER SCREWS on a decoder box (Stuart, 2026-10-04, silver chassis: "the screws are merged into the button and
   *  indicator for the decoder box" — the top screws sat on the status dot and the × key, the bottom ones on the window's
   *  corners). The menus and pop-ups already have none (popupPlate), and the black chassis never showed them; insetting
   *  everything round four screws would cost every box ~10 pt of width and height on a small phone. */
  const deckPlate = useFaceplate().chassis.plate;
  const plate = deckPlate ? popupPlate(deckPlate) : deckPlate;
  const metal = tk.surface === 'metal' && plate != null;
  // ★★★ Transparency OFF on default: one opaque colour ON this view — no BlurView, no tint layer,
  //   no drop shadow (any chassis). See the header.
  const opaque = tk.transparency === 'off';
  const solid = !metal ? tk.solidBg : null;
  const blur = !metal && !solid && !tall ? tk.blur : 0;
  return (
      <View style={[sh.inner, { maxWidth, borderColor: borderColor ?? tk.border },
                    // Silver / black, Transparency ON: the controls-colour glow round the glass
                    // (mockup `0 0 8px L(.18)`) as well as the drop shadow.
                    tk.glow != null && { boxShadow: `0 0 8px ${tk.glow}, 0 4px 14px rgba(0,0,0,0.8)` },
                    metal && { backgroundColor: plate.base },
                    solid != null && { backgroundColor: solid },
                    opaque && NO_DROP_SHADOW,
                    maxHeight != null && Number.isFinite(maxHeight) && { maxHeight }]}
            ref={frameRef} onLayout={onFrameLayout} onTouchStart={onTouchStart}>
        {metal ? (
          // ★ Opaque brushed metal, drawn once (ChassisPlate caches it until the box resizes).
          <ChassisPlate plate={plate} radius={RADIUS} />
        ) : solid != null ? null : (<>
          {Platform.OS === 'ios' && blur > 0 && (
            <BlurView intensity={blur} tint="dark" style={StyleSheet.absoluteFill} />
          )}
          <View style={[StyleSheet.absoluteFill,
                        { backgroundColor: `rgba(${tk.tintRgb},${
                          // ★★ ANDROID HAS NO BLUR BEHIND THESE (iOS: BlurView 35 in SMALL *and* BIG), so the same tints
                          //    read as clear glass on the Moto G35 (Stuart, 2026-10-11, with an iPhone screenshot of BIG
                          //    beside it: darker, frosted, spectrum just visible). Raised on Android only to that look —
                          //    BIG stays the lighter of the two, still a window to TUNE by (AdvRdsPanel header).
                          Platform.OS === 'android'
                            ? (tall ? Math.max(tk.tintTall, 0.80) : Math.max(tk.tint, 0.88))
                            : (tall ? tk.tintTall : tk.tint)})` }]}
                pointerEvents="none" />
        </>)}
        {children}
      </View>
  );
}

/**
 * ★★ beta96 A BODY THAT DRAWS INTO BOTH PANELS FROM ONE INSTANCE (half-open BIG — the scanner: its START / HOLD / SKIP
 * keys above the fold and its band fields, FOUND and settings below share one set of state, so it cannot be drawn
 * twice). The body renders its upper half where it is and hands its lower half to the slot; the slot's outlet, in the
 * lower panel, draws it. Only the outlet re-renders when the hand-over changes (no render loop).
 *   const slot = usePanelSlot() · body: useLayoutEffect(() => slot.set(<…lower…/>)) · lower panel: <PanelSlotOutlet slot={slot} />
 */
export interface PanelSlot { set: (n: React.ReactNode) => void; get: () => React.ReactNode; sub: (f: () => void) => () => void }
export function usePanelSlot(): PanelSlot {
  return useMemo(() => {
    let node: React.ReactNode = null;
    const subs = new Set<() => void>();
    return {
      set: (n: React.ReactNode) => { node = n; subs.forEach((f) => f()); },
      get: () => node,
      sub: (f: () => void) => { subs.add(f); return () => { subs.delete(f); }; },
    };
  }, []);
}
export function PanelSlotOutlet({ slot }: { slot: PanelSlot }) {
  const n = useSyncExternalStore(slot.sub, slot.get, slot.get);
  return <>{n}</>;
}

/**
 * ★★ ONE CONTENT AREA THAT FLOWS FROM THE UPPER PANEL INTO THE LOWER ONE (half-open BIG, for a body with no natural
 * split — the RTTY / Morse / Whisper text). The same content is laid out in both panels at the same width; the upper
 * shows its first `upperH` points and the lower continues from exactly there, so the column reads straight down
 * across the crease, upper first. The LOWER is the one that scrolls (the finger on it moves both — the upper follows
 * on the UI thread, Animated.event with the native driver); the upper is a window onto the same column.
 *   useFlow() → { y, onScroll(listener) } · <FlowUpper flow height>{content}</FlowUpper> ·
 *   <FlowLower flow upperH height …scroll props>{content}</FlowLower>
 * ★ `content` must be pure (it is rendered twice): text, not a view with an imperative ref.
 */
export function useFlow() {
  const y = React.useRef(new Animated.Value(0)).current;
  const neg = React.useMemo(() => Animated.multiply(y, -1), [y]);
  const onScroll = React.useCallback((listener?: (e: any) => void) =>
    Animated.event([{ nativeEvent: { contentOffset: { y } } }], { useNativeDriver: true, listener }), [y]);
  return { y, neg, onScroll };
}
export type Flow = ReturnType<typeof useFlow>;

export function FlowUpper({ flow, height, style, children }: {
  flow: Flow; height: number; style?: StyleProp<ViewStyle>; children: React.ReactNode;
}) {
  return (
    <View style={{ height, overflow: 'hidden' }} pointerEvents="none">
      <Animated.View style={[style, { transform: [{ translateY: flow.neg }] }]}>{children}</Animated.View>
    </View>
  );
}

export const FlowLower = React.forwardRef<ScrollView, {
  flow: Flow; upperH: number; height: number; contentStyle?: StyleProp<ViewStyle>; style?: StyleProp<ViewStyle>;
  onScroll?: (e: any) => void; children: React.ReactNode;
} & Omit<React.ComponentProps<typeof ScrollView>, 'onScroll' | 'style' | 'children'>>(function FlowLower(
  { flow, upperH, height, contentStyle, style, onScroll, children, ...rest }, ref) {
  const handler = React.useMemo(() => flow.onScroll(onScroll), [flow, onScroll]);
  return (
    <Animated.ScrollView ref={ref as any} style={[style, { height }]} scrollEventThrottle={16} {...rest} onScroll={handler}>
      {/* ★ The column pulled up by the upper panel's height: what the upper shows is not repeated here, and the
          scroll range is exactly what is left below it. */}
      <View style={[contentStyle, { marginTop: -upperH }]}>{children}</View>
    </Animated.ScrollView>
  );
});

/**
 * Everything below the header. On glass it is nothing at all (the children render exactly as they
 * did); on metal it is the recessed dark window the data sits in (mockup: #070605, margin 0 8 8,
 * radius 6, an inner shadow at the top and a light lip below), so the read-outs keep their
 * light-on-dark colours on a silver plate.
 * ★ The window's 8 pt bottom margin is height a panel must budget for — `decoderBodyInset(tk)`.
 */
export function DecoderBody({ style, children }: { style?: StyleProp<ViewStyle>; children: React.ReactNode }) {
  const tk = useDecoderTokens();
  const w = tk.window;
  if (!w) return <>{children}</>;
  return (
    <View style={[sh.window, { marginHorizontal: w.inset, marginBottom: w.inset, borderRadius: w.radius,
                               backgroundColor: w.bg }, style]}>
      {children}
      <View pointerEvents="none" style={[sh.windowShade, { borderTopLeftRadius: w.radius, borderTopRightRadius: w.radius }]} />
      <View pointerEvents="none" style={[sh.windowLip, { backgroundColor: w.lip, left: w.radius, right: w.radius }]} />
    </View>
  );
}

/** Height the body's window adds below it (0 on glass) — for panels that size their body from
 *  the screen and must not let BIG grow past the notch. */
export function decoderBodyInset(tk: DecoderTokens): number {
  return tk.window ? tk.window.inset : 0;
}

// ── Header ────────────────────────────────────────────────────────────────────

/** The header row. Pressable when `onPress` is given (DecoderPanel's tap-to-minimise). */
export function DecoderHeader({ onPress, style, children }: {
  onPress?: () => void; style?: StyleProp<ViewStyle>; children: React.ReactNode;
}) {
  const tk = useDecoderTokens();
  // Metal: no hairline, 6 pt under the header before the window (mockup `padding-bottom: 6px`).
  const st = [sh.header, tk.hdrBdr ? { borderBottomColor: tk.hdrBdr } : sh.headerMetal, style];
  if (onPress) {
    return <TouchableOpacity style={st} onPress={onPress} activeOpacity={0.85}>{children}</TouchableOpacity>;
  }
  return <View style={st}>{children}</View>;
}

export function DecoderTitle({ minimised = false, style, children }: {
  minimised?: boolean; style?: StyleProp<TextStyle>; children: React.ReactNode;
}) {
  const tk = useDecoderTokens();
  return (
    <Text style={[sh.title, { color: minimised ? tk.titleMin : tk.title }, engraveStyle(tk), style]}
          numberOfLines={1}>
      {children}
    </Text>
  );
}

export type DecoderKeyTone = 'normal' | 'accent' | 'close';

/** Style of a default-chassis (outline) header key's box. `active` = a latched state. */
export function decoderKeyStyle(tk: DecoderTokens, active = false): ViewStyle {
  return active
    ? { ...sh.key, borderColor: tk.keyBorderAct, backgroundColor: tk.keyBgAct }
    : { ...sh.key, borderColor: tk.keyBorder };
}

/** Style of a header key's legend. `accent` lights the legend without latching the key (SAVE). */
export function decoderKeyTextStyle(tk: DecoderTokens, active = false,
                                    tone: DecoderKeyTone = 'normal'): TextStyle {
  const color = tone === 'close' ? tk.close
              : (active || tone === 'accent') ? tk.keyTextAct : tk.keyText;
  return {
    ...sh.keyTxt, color,
    // The cap's lit legend glows (mockup `text-shadow: 0 0 4px L(.55)`).
    ...(tk.keyGlow ? { textShadowColor: tk.keyGlow, textShadowRadius: 4, textShadowOffset: { width: 0, height: 0 } } : null),
  };
}

/**
 * A header key's legend. ★ Use this, not a bare Text, for a key whose legend is not a plain
 * `label`: on silver it lays the deck keys' dark shade under the lit colour (§5), which a single
 * RN text shadow cannot do alongside the glow.
 */
export function DecoderKeyLabel({ active = false, tone = 'normal', style, children }: {
  active?: boolean; tone?: DecoderKeyTone; style?: StyleProp<TextStyle>; children: React.ReactNode;
}) {
  const tk = useDecoderTokens();
  const base = decoderKeyTextStyle(tk, active, tone);
  if (!tk.keyShade) return <Text style={[base, style]}>{children}</Text>;
  return (
    <View>
      <Text style={[base, style, sh.keyShade, { color: tk.keyShade }]}>{children}</Text>
      <Text style={[base, style]}>{children}</Text>
    </View>
  );
}

const AnimatedPressable = Reanimated.createAnimatedComponent(Pressable);

export type DecoderKeyProps = Omit<PressableProps, 'style' | 'children'> & {
  label?: string; active?: boolean; tone?: DecoderKeyTone;
  style?: StyleProp<ViewStyle>; textStyle?: StyleProp<TextStyle>;
  children?: React.ReactNode;
};

/**
 * A header key — a DOME KEY on every chassis (§5, §10: "the decoder header keys, on every chassis,
 * including default, where they keep today's look but still use useDomeKey()").
 *   • default — an outline key in the controls colour at rest; the press snaps the legend down 2 pt and dims the face.
 *   • silver / black — the mockup's cap (silver #c4c1ba / black #1c1d20 → #0c0c0e, a 1 pt top
 *     highlight, a cast shadow that goes on the click), legend lit in the controls colour.
 * ★ Snap, click and dim on press-IN (useDomeKey: 45 ms curve on the UI thread, haptic at its end,
 *   gated on the controls-haptics switch); the action on release, as every dome key.
 * ★ Every header key in every panel must come through here rather than a local Touchable, or it
 *   will be the one key that does not click.
 */
export const DecoderKey = React.forwardRef<View, DecoderKeyProps>(function DecoderKey(
  { label, active = false, tone = 'normal', style, textStyle, children, disabled,
    onPressIn, onPressOut, ...rest }, ref) {
  const tk = useDecoderTokens();
  const { progress, pressIn, pressOut } = useDomeKey({ silent: true });   // ★ not front panel: snaps, no click
  const cap = tk.cap;

  const travel = useAnimatedStyle(() => ({ transform: [{ translateY: progress.value * DOME_TRAVEL }] }));
  const dim = useAnimatedStyle(() => ({ opacity: Math.max(0, Math.min(1, progress.value)) }));
  const castOpacity = cap?.castOpacity ?? 0;
  const capMotion = useAnimatedStyle(() => ({
    transform: [{ translateY: progress.value * DOME_TRAVEL }],
    // The cast shadow is gone when the cap is down (§5).
    shadowOpacity: castOpacity * (1 - Math.max(0, Math.min(1, progress.value))),
  }), [castOpacity]);

  const onIn  = disabled ? undefined : (e: any) => { pressIn(); onPressIn?.(e); };
  const onOut = disabled ? undefined : (e: any) => { pressOut(); onPressOut?.(e); };
  const legend = label != null
    ? <DecoderKeyLabel active={active} tone={tone} style={textStyle}>{label}</DecoderKeyLabel>
    : children;

  if (!cap) {
    return (
      <Pressable ref={ref} accessibilityRole="button" disabled={disabled} onPressIn={onIn} onPressOut={onOut}
        style={[decoderKeyStyle(tk, active), sh.keyClip, style]} {...rest}>
        <Reanimated.View pointerEvents="none"
          style={[StyleSheet.absoluteFill, { backgroundColor: 'rgba(0,0,0,0.16)' }, dim]} />
        <Reanimated.View style={travel}>{legend}</Reanimated.View>
      </Pressable>
    );
  }

  return (
    <AnimatedPressable ref={ref as any} accessibilityRole="button" disabled={disabled}
      onPressIn={onIn} onPressOut={onOut}
      style={[sh.key, sh.cap, { backgroundColor: cap.base, borderColor: cap.border, shadowColor: cap.cast,
                                shadowOpacity: cap.castOpacity }, style, capMotion]}
      {...rest}>
      {/* The cap's sheen: light over the top 45 %, a shade at the foot, a 1 pt highlight on the edge. */}
      {/* ★★★ Flex shares of a layer pinned to the cap, never percentage heights — a decoder key in a
          multi-line wrap (the mode grid) would paint the ghost slabs the chat drawer did (capSheen.ts). */}
      <View pointerEvents="none" style={sh.capSheen}>
        <View style={[sh.capHi, { backgroundColor: cap.hi }]} />
        <View style={sh.capMid} />
        <View style={[sh.capLo, { backgroundColor: cap.lo }]} />
      </View>
      <View pointerEvents="none" style={[sh.capTop, { backgroundColor: cap.topLine }]} />
      {/* Clicked: brightness .84 / .82 and an inset shadow from the top edge. */}
      <Reanimated.View pointerEvents="none" style={[sh.capDown, dim]}>
        <View style={[StyleSheet.absoluteFill, { backgroundColor: `rgba(0,0,0,${1 - cap.pressDim})` }]} />
        <View style={sh.capInset} />
      </Reanimated.View>
      {legend}
    </AnimatedPressable>
  );
});

const sh = StyleSheet.create({
  wrap:  { position: 'absolute', left: 8, right: 8, zIndex: DECODER_BOX_Z, alignItems: 'center' },
  inner: {
    width: '100%',
    borderWidth: 1, borderRadius: RADIUS,
    shadowColor: '#000', shadowOffset: { width: 0, height: 4 },
    shadowOpacity: 0.80, shadowRadius: 14, elevation: 16,
    overflow: 'hidden',
  },
  window: {
    flexShrink: 1, borderWidth: 1, borderColor: 'rgba(0,0,0,0.8)',
  },
  windowShade: { position: 'absolute', left: 0, right: 0, top: 0, height: 4, backgroundColor: 'rgba(0,0,0,0.55)' },
  windowLip:   { position: 'absolute', bottom: -2, height: 1 },
  header: {
    flexDirection: 'row', alignItems: 'center', gap: 6,
    paddingHorizontal: 12, paddingVertical: 8,
    borderBottomWidth: StyleSheet.hairlineWidth,
  },
  headerMetal: { borderBottomWidth: 0, paddingBottom: 6 },
  title:  { fontSize: 11, letterSpacing: 2, fontFamily: DECODER_FONT, flexShrink: 0 },
  key:    { borderWidth: 1, borderRadius: 4, paddingHorizontal: 8, paddingVertical: 3 },
  keyClip: { overflow: 'hidden' },
  keyTxt: { fontFamily: DECODER_FONT, fontSize: 11 },
  keyShade: { position: 'absolute', left: 0, right: 0, top: -0.5, textShadowRadius: 0 },
  cap:     { borderRadius: 5, shadowOffset: { width: 0, height: 1.5 }, shadowRadius: 1, elevation: 1 },
  ...CAP_SHEEN(4),
  capTop:  { position: 'absolute', left: 3, right: 3, top: 0, height: 1 },
  capDown: { position: 'absolute', left: 0, right: 0, top: 0, bottom: 0, borderRadius: 4, overflow: 'hidden' },
  capInset: { position: 'absolute', left: 0, right: 0, top: 0, height: 2, backgroundColor: 'rgba(0,0,0,0.45)' },
});
