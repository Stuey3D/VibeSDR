/**
 * ScreenNav — the HIGHLIGHT on the receiver screen itself, for a hardware keyboard (Stuart, 2026-10-18).
 *
 * ★★★ ONE SCHEME, FULL PARITY with the game controller on the web page and the Apple TV remote: arrows / W A S D move
 *   a highlight box between the screen's controls (the frequency box, the mode, the step, audio, the menu, chat, the
 *   servers chip, the decoder box), Enter presses the highlighted one, < > tune and - + zoom from anywhere. This
 *   replaces the old letters (D demodulator, M menu, S step, A audio, C chat), Enter-opens-the-frequency-box, the
 *   arrows tuning and zooming, and Tab into the decoder box.
 *
 * ★ Direction is judged on the controls' boxes ON SCREEN (src/utils/gamepadNav.ts pickNext — the same picker the web
 *   page's pad uses), so it follows whatever layout is showing: portrait, landscape, iPad, Mac window, hidden controls.
 * ★ Controls join with `ref={screenNavRef('id', onPress)}` (mergeRefs with a tourRef where there is one). Only one of a
 *   portrait/landscape pair is ever mounted, so one id serves both — the Coachmark registry's rule.
 */
import { useCallback, useEffect, useRef, useState } from 'react';
import { Dimensions, View } from 'react-native';
import { pickNext, type Box, type Dir } from '../utils/gamepadNav';

const nodes = new Map<string, any>();
const presses = new Map<string, () => void>();
/** ★ ADJUSTABLE stops (a slider): left / right on it change its value instead of moving the highlight (Stuart,
 *  2026-10-30, the two-server balance: "the navigation moves to the control and left/right adjusts it"). */
const adjusts = new Map<string, (step: -1 | 1) => void>();
/** ★ A stop's fixed neighbour in one direction, where the geometric pick would land elsewhere (the balance's UP is the
 *  card's collapse key — Stuart: "move up again selects the collapse button"). */
const links = new Map<string, Partial<Record<Dir, string>>>();

/** Make `id` adjustable with left / right (undefined = not any more). */
export function screenNavAdjust(id: string, step: ((s: -1 | 1) => void) | undefined) {
  if (step) adjusts.set(id, step); else adjusts.delete(id);
}
/** Fix where the highlight goes from `id` in some directions (undefined = the geometric pick again). */
export function screenNavLink(id: string, to: Partial<Record<Dir, string>> | undefined) {
  if (to) links.set(id, to); else links.delete(id);
}

/** Attach to a control the screen highlight can land on. `press` is what Enter does there. */
export function screenNavRef(id: string, press: (() => void) | undefined) {
  if (press) presses.set(id, press); else presses.delete(id);
  return (node: any) => {
    if (node) nodes.set(id, node);
    else if (nodes.has(id)) nodes.delete(id);
  };
}

function measure(node: any): Promise<Box | null> {
  return new Promise((resolve) => {
    if (!node || typeof node.measureInWindow !== 'function') { resolve(null); return; }
    let done = false;
    const t = setTimeout(() => { if (!done) { done = true; resolve(null); } }, 250);
    node.measureInWindow((x: number, y: number, w: number, h: number) => {
      if (done) return;
      done = true; clearTimeout(t);
      // ★ Only what is ON SCREEN: hidden controls slide away rather than unmount, and a highlight on something you
      //   cannot see is worse than none.
      const W = Dimensions.get('window');
      const onScreen = x + w > 0 && y + h > 0 && x < W.width && y < W.height;
      resolve(w > 2 && h > 2 && onScreen ? { x, y, w, h } : null);
    });
  });
}

/** Where the highlight goes from `cur` in `dir` (null = start at the top-left control). Null if nowhere. */
export async function screenNavMove(cur: string | null, dir: Dir): Promise<{ id: string; box: Box } | null> {
  const ids = [...nodes.keys()].filter((id) => presses.has(id));
  const boxes = await Promise.all(ids.map((id) => measure(nodes.get(id))));
  const live = ids.map((id, i) => ({ id, box: boxes[i] })).filter((x): x is { id: string; box: Box } => !!x.box);
  if (!live.length) return null;
  const here = cur ? live.find((x) => x.id === cur) : undefined;
  const i = pickNext(here ? here.box : null, live.map((x) => x.box), dir);
  if (i >= 0) return live[i];
  return here ?? null;                        // nothing further that way: stay put
}

/** ★★ 12-23 PUT THE HIGHLIGHT ON `id` (Stuart, controller: after leaving the DAB box "when I move up it tries to select the
 *  labels on the waterfall not the DAB box"). A box that hands the keys back calls this with its own id, so the highlight
 *  sits on it — Enter goes straight back in, and the next move starts from it instead of the top-left label. */
const focusers = new Set<(id: string) => void>();
export function screenNavFocus(id: string) { focusers.forEach((f) => f(id)); }

/** The highlighted control's box now (it may have moved — a rotation, a re-layout). */
export async function screenNavBox(id: string): Promise<Box | null> {
  return measure(nodes.get(id));
}

/** Enter on the highlighted control. False if it is no longer there. */
export function screenNavPress(id: string): boolean {
  const f = presses.get(id);
  if (!f || !nodes.has(id)) return false;
  f();
  return true;
}

/** The highlight box, drawn over the control (window coordinates; the screen's root fills the window). */
export function ScreenNavRing({ box, color }: { box: Box | null; color: string }) {
  if (!box) return null;
  const pad = 4;
  return (
    <View pointerEvents="none" style={{
      position: 'absolute', left: box.x - pad, top: box.y - pad, width: box.w + pad * 2, height: box.h + pad * 2,
      borderWidth: 3, borderColor: color, borderRadius: 10, zIndex: 9999, elevation: 30,
    }} />
  );
}

/**
 * The screen's highlight state, shared by the receiver screen (SDRScreen) and the FM-DX screen (TunerScreen).
 * Attach `rootRef` to the screen's root view and render `ring` inside it; feed `move` / `press` / `clear` from the
 * screen's key listener. `relayout` lists whatever can move the controls (window size, hidden controls, panels).
 */
export function useScreenHighlight(show: boolean, color: string, relayout: unknown[]) {
  const rootRef = useRef<View | null>(null);
  const hlRef = useRef<string | null>(null);
  const [hl, setHlState] = useState<string | null>(null);
  const [box, setBox] = useState<Box | null>(null);
  const place = useCallback((b: Box | null) => {
    if (!b) { setBox(null); return; }
    const root: any = rootRef.current;
    if (!root?.measureInWindow) { setBox(b); return; }
    root.measureInWindow((rx: number, ry: number) => setBox({ x: b.x - (rx || 0), y: b.y - (ry || 0), w: b.w, h: b.h }));
  }, []);
  const set = useCallback((id: string | null, b?: Box | null) => {
    hlRef.current = id; setHlState(id); place(id ? b ?? null : null);
  }, [place]);
  const move = useCallback(async (dir: Dir) => {
    const cur = hlRef.current;
    // ★ A slider under the highlight takes left / right itself.
    const adj = cur && nodes.has(cur) ? adjusts.get(cur) : undefined;
    if (adj && (dir === 'left' || dir === 'right')) { adj(dir === 'left' ? -1 : 1); return; }
    // ★ A fixed neighbour, when it is there and pressable.
    const to = cur ? links.get(cur)?.[dir] : undefined;
    if (to && presses.has(to)) {
      const b = await screenNavBox(to);
      if (b) { set(to, b); return; }
    }
    const r = await screenNavMove(cur, dir);
    if (r) set(r.id, r.box);
  }, [set]);
  /** Enter: press the highlighted control, or — with nothing highlighted yet — show where you are. */
  const press = useCallback(() => {
    const cur = hlRef.current;
    if (cur && screenNavPress(cur)) return;
    void move('down');
  }, [move]);
  const clear = useCallback(() => set(null), [set]);
  useEffect(() => {
    const f = (id: string) => { if (!presses.has(id)) return; void screenNavBox(id).then((b) => { if (b) set(id, b); }); };
    focusers.add(f); return () => { focusers.delete(f); };
  }, [set]);
  // ★ A rotation, a window resize or the controls coming back moves the control — the ring follows it.
  useEffect(() => {
    if (!hl) return;
    const t = setTimeout(() => { void screenNavBox(hl).then((b) => { if (hlRef.current === hl) place(b); }); }, 250);
    return () => clearTimeout(t);
  }, [hl, place, ...relayout]);   // eslint-disable-line react-hooks/exhaustive-deps
  const ring = show && hl ? <ScreenNavRing box={box} color={color} /> : null;
  return { rootRef, ring, move, press, clear };
}
