/**
 * ServersChip — the discoverable "how do I leave the waterfall" control.
 *
 * Community feedback (OARC #sdr): experienced users couldn't find the route back
 * to the instance list — it was buried at the bottom of the menu's INSTANCE
 * section behind a hamburger glyph that read as "settings". The back-swipe is
 * deliberately consumed over the tuning area (it fought the drum), so an on-screen
 * affordance is the ONLY exit — burying it was the whole problem.
 *
 * This is a stateful two-tap control, NOT a double-tap gesture (no timing window):
 *   • Collapsed  →  [instance glyph] ‹ Servers        tap = expand (goes nowhere)
 *   • Expanded   →  ‹ Back to server list  (header, = exit, same x-anchor as the
 *                    chip, so "tap-tap in the same spot" is the muscle-memory exit)
 *                   ♡ Favourite this server  (toggles in place, stays open)
 *                   ☆ Set as default         (toggles in place, stays open)
 *                   ↻ Connection Refresh     (rebuilds every connection, closes the menu)
 *                   ◐ Listen to a 2nd server (V12 — this one keeps playing; back to the list)
 *                   ✕ Stop listening to <the other server> (V12, while two are playing)
 *                   ⌃ collapse handle
 * A stray tap only opens a dismissable panel — nothing destructive happens until a
 * second, deliberate tap on a labelled row. Dismiss: the collapse chevron, or a tap
 * anywhere outside (the header EXITS, it does not collapse — so the outside-tap and
 * chevron are the required non-exit escapes).
 *
 * Self-contained: renders its own full-screen catch-layer while expanded, so the
 * parent mounts it once and passes only the anchor offsets (§5.2) + handlers.
 */
import React, { useState, useCallback, useEffect, useMemo, useRef } from 'react';
import { useListNav, noteTouchInteraction } from './PanelNav';
import { AccessibilityInfo, Animated, Easing, View, Text, Pressable, StyleSheet } from 'react-native';
import { EDGE_TAB_W, EDGE_TAB_H } from './edgeChipGeometry';
import { SERVERS_TAB_Z } from '../utils/serversChipCollapse';
import { Canvas, Rect, RadialGradient, vec } from '@shopify/react-native-skia';
import { useTheme } from '../contexts/ThemeContext';
import SectionIcon from './SectionIcon';
import { useGlassTheme } from './PopupShell';
import { useFaceplate } from '../contexts/FaceplateContext';
import { contrastAccent } from '../utils/contrastAccent';
import { screenNavRef } from './ScreenNav';
import { secondServerHint } from '../services/dualMix';

type Props = {
  /** Bump to open the menu from outside (keyboard Esc). */
  openToken?: number;
  /** Bump to CLOSE it from outside — Esc again, via SDRScreen's one closeAll rule. */
  closeToken?: number;
  /** Report open/closed so SDRScreen's Esc precedence counts this as a panel. */
  onExpandedChange?: (open: boolean) => void;
  top: number;               // anchor from the safe-area/panel top (§5.2)
  left: number;              // Math.max(margin, insets.left) — notch fix
  serverName: string;
  isFavourite: boolean;
  isDefault: boolean;
  onBack: () => void;
  onToggleFavourite: () => void;
  /** ★ 12-10 optional: absent = no row (the FM-DX screen — an FM-DX server cannot be re-opened as the default: it is not
   *  sniffable, connectFav would open it as the wrong kind of server). */
  onSetDefault?: () => void;
  /** Network receivers favourite from here; local USB/RTL-TCP favourite via the
   *  picker, so the row is hidden (parent passes false). */
  canFavourite?: boolean;
  /** ★ Connection Refresh — the app's page refresh for this server (see
   *  services/connectionRefresh.ts). Absent ⇒ the row is not drawn: the parent passes it only where
   *  a refresh can do something (canRefreshConnection), never as a dead row. */
  onRefresh?: () => void;
  /** ★★ V12 TWO SERVERS AT ONCE (src/services/dualServer.ts; Stuart: "We add a new option in the servers chip menu
   *  connect 2nd Server? When tapped it takes us back to the previous page the same as tapping back to directory does
   *  the difference is the audio keeps playing"). Absent ⇒ not drawn — only on a server that can (dualMix.dualEligible),
   *  never as a dead row. */
  onListenSecond?: () => void;
  /** ★★ V12: VFO B is on — the row stays, and says that it will close B (two servers OR VFO A/B, never both). */
  closesVfoB?: boolean;
  /** ★★ V12: while two servers play, the one in the background — "Stop listening to <name>". Absent ⇒ not drawn. */
  otherName?: string;
  onStopOther?: () => void;
  /** Coachmark target — attached to the collapsed chip anchor so the first-run
   *  tour can spotlight it (tourRef from the parent). */
  anchorRef?: React.Ref<View>;
  /** ★ The collapsed chip's width, so the receiver's name opposite can stop short of it (2026-10-16: on an
   *  iPhone 12 "Northampton · 52.31, -0.88 · IO92nh" ran underneath the chip). */
  onChipWidth?: (w: number) => void;
  /** ★★ TUCKED (SDRScreen: a decoder / DAB / Advanced RDS box would cover the full chip — serversChipCollapse.ts): the
   *  chip is its icon-only TAB on the left edge, the health / time edge tabs' language mirrored. Same tap (the menu),
   *  same spoken label. False = the full "‹ Servers" button, as always. */
  compact?: boolean;
  /** The window's left safe-area inset: the tab sits on the physical edge and pads by it, as the edge tabs do. */
  edgeInset?: number;
  /** ★★★ beta96 (Stuart 11-27, Almere) OTHER RADIOS ON THIS SERVER — back to the server's radio list. Absent ⇒ not drawn:
   *  only where the server has another radio (mapExit.otherRadiosDoor), never as a dead row. */
  onOtherRadios?: () => void;
  /** ★ The pad highlight's id (ScreenNav). The copy over a full-screen map takes its own, so it never unregisters the
   *  waterfall's chip under it. */
  navId?: string;
  /** ★★ 12-11 THE ARRIVAL BREATH (useServersChipAutoTuck — the TEF / FM-DX screens; Stuart: the tuck was "extremely easy to
   *  miss"): a soft glow ring round the chip or its tab pulses in and out (the tour spotlight's 0.9 s breath), touch passing
   *  straight through. None with Reduce Motion. Absent = never (the waterfall screen's chip). */
  breathe?: boolean;
};

// Amber pill, shrunk ~12% from the first mockup (which read a touch chunky).
const BACKING      = 'rgba(14,10,4,0.82)';   // legible over live green trace…
const SCRIM        = 'rgba(4,3,1,0.9)';       // …softened by the watchOS-style scrim

export default function ServersChip({
  top, left, serverName, isFavourite, isDefault,
  onBack, onToggleFavourite, onSetDefault, canFavourite = true, anchorRef, onRefresh,
  onListenSecond, closesVfoB = false, otherName, onStopOther,
  openToken = 0,
  closeToken = 0,
  onExpandedChange,
  onChipWidth,
  compact = false,
  edgeInset = 0,
  onOtherRadios,
  navId = 'serversChip',
  breathe = false,
}: Props) {
  const { theme: t } = useTheme();
  const [expanded, setExpanded] = useState(false);

  // ★ Opened from OUTSIDE by bumping `openToken` (the keyboard reaches the chip itself now — the screen highlight,
  // ScreenNav — so nothing bumps it today; kept for the tour and any caller that wants it). A token rather than a
  // boolean prop so the chip keeps owning its own state: the parent asks once, and
  // closing it here does not have to be reported back and mirrored.
  const lastToken = useRef(openToken);
  useEffect(() => {
    if (openToken !== lastToken.current) { lastToken.current = openToken; setExpanded(true); }
  }, [openToken]);

  // ★ BACK closes it. SDRScreen owns the back rule ("something open → close it"), so this
  // menu has to be visible to that rule rather than handling it itself — two owners for one
  // key is how precedence bugs start. It reports its state up and takes a close token back.
  const lastClose = useRef(closeToken);
  useEffect(() => {
    if (closeToken !== lastClose.current) { lastClose.current = closeToken; setExpanded(false); }
  }, [closeToken]);
  useEffect(() => { onExpandedChange?.(expanded); }, [expanded]);   // eslint-disable-line react-hooks/exhaustive-deps

  /* ★★ THE USER'S COLOURS (Stuart, 2026-10-12: "yes colours apply everywhere including directory if possible") —
   *  was a fixed amber (#ffb833). The chip and every row in its menu are KEYS, so they take the CONTROLS colour,
   *  as do the border and separators; the refresh hint under its row is TEXT. useGlassTheme: the glass skin
   *  whatever the chassis — the chip floats over the waterfall, never on a plate. Hearts / stars are toggles here
   *  (keys), not meanings, so they follow the keys too. */
  const pt = useGlassTheme();
  const amber = pt.gold.sel;
  const border = pt.gold.selBorder, sep = pt.ink.border, sepStrong = pt.gold.selBorder;
  const font  = t.font;      // Atkinson (the UI face; Nixie One is only ever the faceplate's, in neon)

  const collapse = useCallback(() => setExpanded(false), []);

  /* ★ Full ↔ tab: a short fade-in of the new form (the deck's ease-out); none at all with Reduce Motion. */
  const fade = useRef(new Animated.Value(1)).current;
  const reduceMotion = useRef(false);
  useEffect(() => { AccessibilityInfo.isReduceMotionEnabled().then((v) => { reduceMotion.current = v; }).catch(() => {}); }, []);
  const firstForm = useRef(true);
  useEffect(() => {
    if (firstForm.current) { firstForm.current = false; return; }
    if (reduceMotion.current) { fade.setValue(1); return; }
    fade.setValue(0);
    Animated.timing(fade, { toValue: 1, duration: 180, easing: Easing.out(Easing.cubic), useNativeDriver: true }).start();
  }, [compact, fade]);
  const tucked = compact && !expanded;
  const glow = useRef(new Animated.Value(0)).current;
  const [rmOn, setRmOn] = useState(false);
  useEffect(() => { AccessibilityInfo.isReduceMotionEnabled().then(setRmOn).catch(() => {}); }, []);
  const breathing = breathe && !expanded && !rmOn;
  /* ★★ 12-11 (Stuart) THE ALERT COLOUR: for the whole arrival the chip (or its tab) is drawn in a bright colour that
   *  CONTRASTS with the listener's display colour (contrastAccent: dark blue VFD → yellow, green → magenta, amber → cyan),
   *  readable on its dark backing — breathing in it, or with Reduce Motion steadily lit in it (no pulse). A step change in
   *  and out; then it settles to its own colours, the look it waits in. */
  const screenRgb = useFaceplate().screen.rgb;
  const lit = breathe && !expanded;
  const accent = useMemo(() => contrastAccent(screenRgb), [screenRgb]);
  const ink = lit ? accent : amber;
  const edge = lit ? accent : border;
  useEffect(() => {
    if (!breathing) { glow.stopAnimation(); glow.setValue(0); return; }
    const loop = Animated.loop(Animated.sequence([
      Animated.timing(glow, { toValue: 1, duration: 900, easing: Easing.inOut(Easing.quad), useNativeDriver: true, isInteraction: false }),
      Animated.timing(glow, { toValue: 0, duration: 900, easing: Easing.inOut(Easing.quad), useNativeDriver: true, isInteraction: false }),
    ]));
    loop.start();
    return () => loop.stop();
  }, [breathing, glow]);
  const onHeader = useCallback(() => { setExpanded(false); onBack(); }, [onBack]);
  // ★ Closes as it fires: the refresh replaces what is on screen, and a menu left open over the
  //   reconnect would read as the refresh not having happened.
  const onRefreshRow = useCallback(() => { setExpanded(false); onRefresh?.(); }, [onRefresh]);
  // ★ V12: both close as they fire — one leaves the screen, the other changes what is playing.
  const onSecondRow = useCallback(() => { setExpanded(false); onListenSecond?.(); }, [onListenSecond]);
  const onStopOtherRow = useCallback(() => { setExpanded(false); onStopOther?.(); }, [onStopOther]);
  // ★ beta96: leaves this radio for the server's radio list — closes as it fires (it leaves the screen).
  const onOtherRadiosRow = useCallback(() => { setExpanded(false); onOtherRadios?.(); }, [onOtherRadios]);
  /** ★ What "Listen to a 2nd server" does, said where it is chosen (also its spoken hint) — with VFO B on, that it
   *  closes B first (two servers OR VFO A/B, never both: dualMix.pairingStart). */
  const secondHint = secondServerHint(closesVfoB);

  // Soft watchOS-style shading behind the collapsed chip: a dark radial that fades
  // to transparent so the chip blends into the waterfall instead of floating as a
  // hard box — the same graduated scrim Apple puts behind the wrist clock/battery.
  const scrim = (w: number, h: number) => (
    <Canvas pointerEvents="none" style={[StyleSheet.absoluteFill, { margin: -SCRIM_PAD }]}>
      <Rect x={0} y={0} width={w + SCRIM_PAD * 2} height={h + SCRIM_PAD * 2}>
        <RadialGradient
          c={vec((w + SCRIM_PAD * 2) / 2, (h + SCRIM_PAD * 2) / 2)}
          r={(w + SCRIM_PAD * 2) / 2}
          colors={[SCRIM, 'rgba(4,3,1,0.55)', 'transparent']}
          positions={[0, 0.6, 1]}
        />
      </Rect>
    </Canvas>
  );

  // ★ Keyboard navigation of the expanded menu. Built from the rows ACTUALLY RENDERED —
  // the favourite row is conditional, so a fixed index list would put focus one row out
  // whenever it is absent. Order matches the JSX below exactly.
  // ★★ INDICES ARE DERIVED, NOT COUNTED BY HAND. With one conditional row the old
  //    `rowFocus(canFavourite ? 2 : 1)` was already awkward; with three it is a bug waiting to
  //    happen — and a keyboard focus that lands one row out is the kind of thing nobody notices
  //    until it activates the wrong control.
  const { rows, at } = useMemo(() => {
    const r: Array<() => void> = [];
    const k: Record<string, number> = {};
    const add = (name: string, fn: () => void) => { k[name] = r.length; r.push(fn); };
    add('header', onHeader);
    if (onOtherRadios) add('radios', onOtherRadiosRow);
    if (canFavourite) add('fav', onToggleFavourite);
    if (onSetDefault) add('default', onSetDefault);
    if (onRefresh) add('refresh', onRefreshRow);
    if (onListenSecond) add('second', onSecondRow);
    if (onStopOther) add('stopOther', onStopOtherRow);
    add('collapse', collapse);
    return { rows: r, at: k };
  }, [canFavourite, onHeader, onOtherRadios, onOtherRadiosRow, onToggleFavourite, onSetDefault, onRefresh, onRefreshRow, onListenSecond, onSecondRow,
      onStopOther, onStopOtherRow, collapse]);

  // Idle-close: a stray key must not leave this sitting over the waterfall with the phone
  // face-down. Touch cancels it — see PanelNav.
  const navFocus = useListNav(expanded, rows.length, (i) => rows[i]?.(), undefined, collapse);
  const rowFocus = (i: number) => (navFocus === i ? [styles.rowFocused, { backgroundColor: pt.ink.focusBg }] : null);

  return (
    // Full-screen, box-none so only the chip / dropdown / catch-layer take touches.
    // ★★★ The open layer goes on THIS view, the one SDRScreen actually stacks — see TOP_MENU_LAYER.
    <View style={[StyleSheet.absoluteFill, expanded ? TOP_MENU_LAYER : tucked && TAB_LAYER]} pointerEvents="box-none"
          onTouchStart={noteTouchInteraction}>
      {/* Catch-layer: swallows the outside tap so dismissing never tunes/pans the
          waterfall, and carries a faint backdrop tint. Behind the dropdown. */}
      {expanded && (
        <Pressable /* nav-skip: the outside-tap catch layer */
          style={[StyleSheet.absoluteFill, { backgroundColor: 'rgba(0,0,0,0.18)' }]}
          onPress={collapse}
          accessibilityRole="button"
          accessibilityLabel="Close server menu"
        />
      )}

      <View ref={anchorRef} collapsable={false}
        style={[{ position: 'absolute', top, left: tucked ? 0 : left }, tucked && TAB_LAYER]}>
        {breathing && (
          <Animated.View pointerEvents="none" style={[StyleSheet.absoluteFill, {
            margin: -4, borderWidth: 2, borderColor: accent, borderRadius: tucked ? 14 : 12,
            ...(tucked ? { borderLeftWidth: 0, borderTopLeftRadius: 0, borderBottomLeftRadius: 0, marginLeft: 0 } : null),
            shadowColor: accent, shadowOpacity: 0.9, shadowRadius: 8, shadowOffset: { width: 0, height: 0 },
            opacity: glow.interpolate({ inputRange: [0, 1], outputRange: [0.15, 0.95] }),
            transform: [{ scale: glow.interpolate({ inputRange: [0, 1], outputRange: [1, 1.04] }) }],
          }]} />
        )}
        {tucked ? (
          // ── Tucked: the icon-only edge tab (the health / time tabs mirrored onto the left edge) ──
          <Animated.View style={{ opacity: fade }}>
            <Pressable
              /* ★ beta95: the tucked tab IS the Servers chip, so it keeps the chip's place in the pad's focus order
               *  (test_nav_coverage) — only one of the two is ever drawn. */
              ref={screenNavRef(navId, () => setExpanded(true))}
              onPress={() => setExpanded(true)}
              hitSlop={{ top: 6, bottom: 6, left: 4, right: 44 - EDGE_TAB_W - 4 }}
              accessibilityRole="button"
              accessibilityLabel="Servers — tap to switch receiver or return to the list"
              style={({ pressed }) => [styles.tab, {
                borderColor: edge, width: EDGE_TAB_W + edgeInset, paddingLeft: edgeInset, opacity: pressed ? 0.7 : 1,
              }, lit && { borderWidth: 2.5 }]}
            >
              <SectionIcon name="instance" size={GLYPH - 2} color={ink} />
              <Text style={[styles.tabChev, { color: ink }]}>‹</Text>
            </Pressable>
          </Animated.View>
        ) : !expanded ? (
          // ── Collapsed chip ──────────────────────────────────────────────────
          <Animated.View style={{ opacity: fade }}>
          <Pressable
            ref={screenNavRef(navId, () => setExpanded(true))}
            onPress={() => setExpanded(true)}
            onLayout={onChipWidth ? (e) => onChipWidth(Math.ceil(e.nativeEvent.layout.width)) : undefined}
            hitSlop={8}
            accessibilityRole="button"
            accessibilityLabel="Servers — tap to switch receiver or return to the list"
            style={({ pressed }) => [styles.chip, {
              borderColor: edge, opacity: pressed ? 0.85 : 1,
            }, lit && { borderWidth: 2.5 }]}
          >
            <MeasuredScrim render={scrim} />
            <SectionIcon name="instance" size={GLYPH} color={ink} />
            <Text style={[styles.chevron, { color: ink, fontFamily: font }]}>‹</Text>
            <Text style={[styles.label, { color: ink, fontFamily: font }]}>Servers</Text>
          </Pressable>
          </Animated.View>
        ) : (
          // ── Expanded dropdown ───────────────────────────────────────────────
          <View style={[styles.menu, { borderColor: border }]}>
            {/* ★★ 12-12 THE SERVER'S NAME, as the menu's heading (Stuart: "the server name at the top can be a header in the
                servers chip, and that can also apply everywhere else too as it would then compensate for the in spectrum
                Server Name having to be hidden on the Duo"). The TEF screens lost their header row the same day, so this is
                where their name lives. TEXT, not a key: no nav stop (rows/at above list only the keys), wraps to two lines. */}
            {!!serverName && (
              <View style={styles.nameHead} accessibilityRole="header">
                <Text style={[styles.nameText, { color: pt.ink.textDim, fontFamily: font }]} numberOfLines={2} ellipsizeMode="tail">
                  {serverName}
                </Text>
              </View>
            )}
            {!!serverName && <View style={[styles.sep, { backgroundColor: sep }]} />}
            {/* Header = the exit, at the chip's x-anchor (tap-tap same spot) */}
            <Pressable onPress={onHeader} style={[styles.row, rowFocus(0)]}
              accessibilityRole="button" accessibilityLabel="Back to server list">
              <SectionIcon name="instance" size={GLYPH} color={amber} />
              <Text style={[styles.chevron, { color: amber, fontFamily: font }]}>‹</Text>
              <Text style={[styles.rowText, { color: amber, fontFamily: font }]}>Back to server list</Text>
            </Pressable>

            {/* ★★★ beta96 (Stuart 11-27, Almere) the server's OTHER RADIOS — right under the exit: the two ways off this radio */}
            {onOtherRadios && (
              <Pressable onPress={onOtherRadiosRow} style={[styles.row, rowFocus(at.radios)]}
                accessibilityRole="button" accessibilityLabel="Other radios on this server">
                <Text style={[styles.rowGlyph, { color: amber, fontFamily: font }]}>⇄</Text>
                <Text style={[styles.rowText, { color: amber, fontFamily: font }]}>Other radios on this server</Text>
              </Pressable>
            )}

            <View style={[styles.sep, { backgroundColor: sepStrong }]} />

            {canFavourite && (
              <Pressable onPress={onToggleFavourite} style={[styles.row, rowFocus(at.fav)]}
                accessibilityRole="button"
                accessibilityLabel={isFavourite ? 'Remove from favourites' : 'Favourite this server'}>
                <Text style={[styles.rowGlyph, { color: amber, fontFamily: font }]}>{isFavourite ? '♥' : '♡'}</Text>
                <Text style={[styles.rowText, { color: amber, fontFamily: font }]}>{isFavourite ? 'Remove favourite' : 'Add favourite'}</Text>
              </Pressable>
            )}

            {onSetDefault && (
            <Pressable onPress={onSetDefault} style={[styles.row, rowFocus(at.default)]}
              accessibilityRole="button"
              accessibilityLabel={isDefault ? 'Clear default server' : 'Set as default server'}>
              <Text style={[styles.rowGlyph, { color: amber, fontFamily: font }]}>{isDefault ? '★' : '☆'}</Text>
              <Text style={[styles.rowText, { color: amber, fontFamily: font }]}>{isDefault ? 'Clear default' : 'Set as default'}</Text>
            </Pressable>
            )}

            {/* ★ Connection Refresh — below a separator: the rows above change how the app keeps
                this server, this one acts on the connection itself. Two lines, because a row that
                rebuilds every socket should say when to reach for it. */}
            {onRefresh && (
              <>
                <View style={[styles.sep, { backgroundColor: sep }]} />
                <Pressable onPress={onRefreshRow} style={[styles.row, styles.rowTop, rowFocus(at.refresh)]}
                  accessibilityRole="button" accessibilityLabel="Connection Refresh"
                  accessibilityHint={REFRESH_HINT}>
                  <Text style={[styles.rowGlyph, { color: amber, fontFamily: font }]}>↻</Text>
                  <View style={styles.rowCol}>
                    <Text style={[styles.rowText, { color: amber, fontFamily: font }]}>Connection Refresh</Text>
                    <Text style={[styles.rowSub, { color: pt.ink.textDim, fontFamily: font }]}>{REFRESH_HINT}</Text>
                  </View>
                </Pressable>
              </>
            )}

            {/* ★★ V12 TWO SERVERS — below their own separator: these change what you HEAR, not this connection. */}
            {(onListenSecond || onStopOther) && <View style={[styles.sep, { backgroundColor: sep }]} />}
            {onListenSecond && (
              <Pressable onPress={onSecondRow} style={[styles.row, styles.rowTop, rowFocus(at.second)]}
                accessibilityRole="button" accessibilityLabel="Listen to a 2nd server"
                accessibilityHint={secondHint}>
                <Text style={[styles.rowGlyph, { color: amber, fontFamily: font }]}>◐</Text>
                <View style={styles.rowCol}>
                  <Text style={[styles.rowText, { color: amber, fontFamily: font }]}>Listen to a 2nd server</Text>
                  <Text style={[styles.rowSub, { color: pt.ink.textDim, fontFamily: font }]}>{secondHint}</Text>
                </View>
              </Pressable>
            )}
            {onStopOther && (
              <Pressable onPress={onStopOtherRow} style={[styles.row, rowFocus(at.stopOther)]}
                accessibilityRole="button" accessibilityLabel={`Stop listening to ${otherName ?? 'the other server'}`}>
                <Text style={[styles.rowGlyph, { color: amber, fontFamily: font }]}>✕</Text>
                <Text style={[styles.rowText, styles.rowCol, { color: amber, fontFamily: font }]} numberOfLines={2}>
                  Stop listening to {otherName ?? 'the other server'}
                </Text>
              </Pressable>
            )}

            {/* Collapse handle — the non-exit escape from an accidental open */}
            <Pressable onPress={collapse} style={[styles.collapse, rowFocus(at.collapse)]} hitSlop={8}
              accessibilityRole="button" accessibilityLabel="Close server menu">
              <View style={[styles.grab, { backgroundColor: sep }]} />
              <Text style={[styles.collapseChevron, { color: amber, fontFamily: font }]}>⌃</Text>
            </Pressable>
          </View>
        )}
      </View>
    </View>
  );
}


/** The row's description — exact wording agreed with Stuart, 2026-10-01. Also its spoken hint. */
const REFRESH_HINT = 'Use this if you are experiencing odd connection related issues, most can be '
                   + 'resolved by simply refreshing the connection to the server.';

// Chip sizing — shrunk from the mockup so it doesn't dominate the spectrum.
const GLYPH     = 16;
const FONT_SZ   = 17;
const SCRIM_PAD = 14;   // how far the soft scrim bleeds past the pill

// The scrim Canvas needs the pill's measured size; grab it via onLayout and only
// render the gradient once we have it (a zero-size Canvas draws nothing).
function MeasuredScrim({ render }: { render: (w: number, h: number) => React.ReactNode }) {
  const [size, setSize] = useState<{ w: number; h: number } | null>(null);
  return (
    <View
      style={StyleSheet.absoluteFill}
      pointerEvents="none"
      onLayout={(e) => {
        const { width, height } = e.nativeEvent.layout;
        if (!size || Math.abs(size.w - width) > 1 || Math.abs(size.h - height) > 1) {
          setSize({ w: width, h: height });
        }
      }}
    >
      {size ? render(size.w, size.h) : null}
    </View>
  );
}

/* ★★ OPEN, IT IS TOPMOST (Stuart, 2026-10-30: "when the servers chip is open it needs to be topmost" — it opened behind
 *  the DAB station strip on the Mac and the DAB box on the iPhone). Above every layer on the SDR screen; the backdrop
 *  sits with it, so a tap outside closes it rather than reaching a box. Closed, the chip keeps its ordinary place.
 *
 * ★★★ ON THE ROOT, NOT THE ROWS (Stuart, beta93, 2026-11-25: "I can't exit the server when DAB is running" — the menu
 *  still opened UNDER the DAB box, BIG and SMALL). The 10-30 fix put zIndex 300 on the backdrop and the dropdown, which
 *  are children of this component's full-screen root. zIndex (and Android's elevation) only orders a view among its
 *  OWN SIBLINGS — so 300 lifted the menu above the chip's own backdrop and nothing else, while the root itself sat at
 *  0, in render order, before the DAB / Advanced RDS / decoder boxes' RotateFade wrappers that SDRScreen draws after
 *  it. The band now goes on the root while open: that is the view SDRScreen's root stacks against the boxes, the edge
 *  tabs, the deck, the banners and the chat layer (300 / elevation 40).
 *  9000 is above all of those and the crash card (PanelBoundary, 999), and BELOW the first-run tour (Coachmark, 9999),
 *  the keyboard focus ring (ScreenNav, 9999) and the controller notice (PadNotice, 9600), which must still draw over
 *  an open menu. scripts/check-servers-menu-layer.mjs holds it there. */
export const TOP_MENU_LAYER = { zIndex: 9000, elevation: 9000 } as const;   // = SERVERS_MENU_Z (serversChipCollapse)
/** ★ Tucked, it sits with the edge tabs (EdgeChip, 251) — above the box it is tucked beside, so it can still be tapped.
 *  On the ROOT too (as TOP_MENU_LAYER), since a child's zIndex only orders it inside this layer. */
const TAB_LAYER = { zIndex: SERVERS_TAB_Z, elevation: SERVERS_TAB_Z } as const;

const styles = StyleSheet.create({
  chip: {
    flexDirection: 'row', alignItems: 'center',
    paddingVertical: 6, paddingHorizontal: 11, borderRadius: 9,
    borderWidth: 1.2, backgroundColor: BACKING, gap: 6,
    // A little lift so the pill reads above the scrim.
    shadowColor: '#000', shadowOpacity: 0.5, shadowRadius: 6, shadowOffset: { width: 0, height: 1 },
  },
  chevron:  { fontSize: FONT_SZ, marginTop: -1 },
  // ★ The tucked tab — EdgeChip's tab mirrored: open and flush on the LEFT (the glass edge), rounded on the right.
  tab:      { height: EDGE_TAB_H, borderTopRightRadius: 12, borderBottomRightRadius: 12,
              // ★ Near-opaque, with a cast shadow: it sits OVER a box's rows and must read over them.
              borderWidth: 1.5, borderLeftWidth: 0, backgroundColor: 'rgba(14,12,8,0.96)',
              shadowColor: '#000', shadowOpacity: 0.6, shadowRadius: 6, shadowOffset: { width: 1, height: 1 },
              alignItems: 'center', justifyContent: 'center', gap: 2 },
  tabChev:  { fontSize: 20, fontWeight: '700', lineHeight: 20, marginTop: -2 },
  label:    { fontSize: FONT_SZ, letterSpacing: 0.5 },
  menu: {
    minWidth: 234, borderRadius: 11, borderWidth: 1.2,
    backgroundColor: 'rgba(14,10,4,0.94)', paddingVertical: 4,
    shadowColor: '#000', shadowOpacity: 0.6, shadowRadius: 10, shadowOffset: { width: 0, height: 3 },
  },
  // Focus is a tint, not a border: these rows sit flush in a small dropdown and a
  // border would shift the whole menu as focus moved.
  rowFocused: {},   // ★ tint inline: pt.ink.focusBg (white on green controls, 2026-10-12)
  row: {
    flexDirection: 'row', alignItems: 'center', gap: 9,
    paddingVertical: 11, paddingHorizontal: 13,
  },
  rowGlyph:  { fontSize: 17, width: GLYPH, textAlign: 'center' },
  rowText:   { fontSize: 16, letterSpacing: 0.3 },
  // ★ Two-line row: glyph on the title's line, the description wrapping beneath it. The width cap
  //   keeps the menu at its usual size rather than stretching to one very long line.
  rowTop:    { alignItems: 'flex-start' },
  rowCol:    { flexShrink: 1, maxWidth: 236 },
  rowSub:    { fontSize: 12.5, lineHeight: 16, letterSpacing: 0.2, opacity: 0.72, marginTop: 2 },
  sep:       { height: StyleSheet.hairlineWidth, marginHorizontal: 8, marginVertical: 1 },
  // ★★ 12-12 the server's name heading the menu — capped at the rows' width so a long name wraps instead of widening it
  nameHead:  { paddingTop: 8, paddingBottom: 7, paddingHorizontal: 13, maxWidth: 262 },
  nameText:  { fontSize: 13, fontWeight: '700', letterSpacing: 0.6 },
  collapse:  { alignItems: 'center', paddingTop: 5, paddingBottom: 7 },
  grab:      { width: 34, height: 3, borderRadius: 2, marginBottom: 1 },
  collapseChevron: { fontSize: 15, marginTop: -3 },
});
