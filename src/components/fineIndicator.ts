/**
 * ★★ 12-11 FINE INDICATOR (Stuart): when fine tuning ENGAGES by use — the drum held + moved slowly, the stick turned
 * slowly, a MIDI / controller wheel turned slowly, Shift + , . — a HAPTIC THUMP (heavier than a fine click's tick; the
 * controls-haptics switch rules it), and the step button's label alternates FINE ↔ the fine step (utils/fineBySpeed
 * fineAltLabel, drawn by ControlsBar `fineStep`). The FINE key's latch shows the same label (the screen ORs it in) but
 * has its own key press feel, so it does not thump.
 *
 *  engage(holdMs?)  — fine is on now. No holdMs = until release() (the drum: its lift / a normal-speed move); holdMs =
 *                     ends that long after the LAST engage (stick / wheel / MIDI: they have no release).
 *  release()        — fine has ended (a normal step, the drum lifted).
 */
import { useCallback, useEffect, useRef, useState } from 'react';
import * as Haptics from 'expo-haptics';
import { getControlHaptics, noteThump } from './controlHaptics';
import { FINE_LABEL_MS, fineAltLabel, FineEngage, FineLatch } from '../utils/fineBySpeed';

/** The thump on entering fine — heavier than the fine detent's Light tick. */
export function fineThump() {
  if (!getControlHaptics()) return;
  noteThump();   // ★ the drum's ticks hold off THUMP_QUIET_MS — nothing lands on top of it
  Haptics.impactAsync(Haptics.ImpactFeedbackStyle.Heavy).catch(() => {});
}

export function useFineIndicator() {
  const [on, setOn] = useState(false);
  const core = useRef(new FineEngage()).current;   // the once-per-engagement rule (utils/fineBySpeed, tested)
  const onRef = useRef(false);
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const release = useCallback(() => {
    if (timer.current) { clearTimeout(timer.current); timer.current = null; }
    if (core.release()) { onRef.current = false; setOn(false); }
  }, [core]);
  const engage = useCallback((holdMs?: number) => {
    // ★ the thump FIRST (before the state change re-renders the screen), once per engagement
    if (core.engage()) { fineThump(); onRef.current = true; setOn(true); }
    if (timer.current) { clearTimeout(timer.current); timer.current = null; }
    if (holdMs) timer.current = setTimeout(release, holdMs);
  }, [release, core]);
  useEffect(() => () => { if (timer.current) clearTimeout(timer.current); }, []);
  return { on, onRef, engage, release };
}

/** The step button's label: `fineLabel` set → alternates FINE ↔ it every FINE_LABEL_MS (starting on FINE); null → `normal`. */
export function useFineAltLabel(normal: string, fineLabel: string | null): string {
  const [phase, setPhase] = useState(0);
  useEffect(() => {
    setPhase(0);
    if (fineLabel === null) return;
    const id = setInterval(() => setPhase((p) => p + 1), FINE_LABEL_MS);
    return () => clearInterval(id);
  }, [fineLabel]);
  return fineAltLabel(normal, fineLabel, phase);
}

/** ★★ 12-12 FINE turned OFF by a double tap on the drum — a light tick (the thump was its way in). */
export function fineOffTick() {
  if (!getControlHaptics()) return;
  noteThump();
  Haptics.impactAsync(Haptics.ImpactFeedbackStyle.Light).catch(() => {});
}

/** ★★ 12-12 a screen's ONE FINE state (utils/fineBySpeed FineLatch) with its timer: `on` for drawing (the FINE key's light,
 *  the step button's FINE label), `untilRef` for handlers, `run(f)` to change it (f gets the latch and the time). */
export function useFineLatch() {
  const latch = useRef(new FineLatch()).current;
  const [on, setOn] = useState(false);
  const untilRef = useRef(0);
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const sync = useCallback(() => {
    const now = Date.now();
    untilRef.current = latch.until;
    if (timer.current) { clearTimeout(timer.current); timer.current = null; }
    const live = latch.on(now);
    if (live && Number.isFinite(latch.until)) {
      timer.current = setTimeout(() => { timer.current = null; latch.off(); untilRef.current = 0; setOn(false); }, latch.until - now);
    }
    setOn(live);
  }, [latch]);
  const run = useCallback((f: (l: FineLatch, now: number) => void) => { f(latch, Date.now()); sync(); }, [latch, sync]);
  useEffect(() => () => { if (timer.current) clearTimeout(timer.current); }, []);
  return { on, untilRef, run };
}
